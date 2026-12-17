// Included in Flight, which owns one FGFDMExec and the fixed-step state.
static constexpr double dt = 1. / 240., deg = 57.29577951308232;
struct Cell
{
  signed short height;
  unsigned char cover;
  signed char heat;
  unsigned char rough;
};
static_assert(sizeof(Cell) == 6); // on disk the fields are packed, read separately
std::vector<Cell> cells;
TrainerCommand loaded;
TrainerState systems;
FlightState prior{};
bool loadedOnce = false, apBlocked = false, latched = false, hasStarted = false;
double starterSeconds = 0, airborne = 0, sink = 0, lastImpact = -10, apTrim = 0, rollServo = 0,
       pitchServo = 0;
double separation = 0, rotation = 0, prevRoll = 0, elapsed = 0, oilLoss = 0;
int priorMode = 0;
double property(const char *id)
{
  return sim.GetPropertyValue(id);
}
static double unit(double x)
{
  return std::clamp(x, 0., 1.);
}
void readAir(const char *surface)
{
  auto file = std::filesystem::path(surface).parent_path() / "airspace.bin";
  std::ifstream in(file, std::ios::binary);
  if (!in)
    return; // legacy non-regional step entry points
  char header[40];
  std::vector<unsigned char> data(1024 * 1024 * 5);
  if (!in.read(header, 40) || std::string(header, 8) != "LKAIR001" ||
      !in.read(reinterpret_cast<char *>(data.data()), data.size()) || in.peek() != EOF)
    throw std::runtime_error("Invalid airspace.bin");
  cells.resize(1024 * 1024);
  for (unsigned i = 0; i < cells.size(); ++i)
  {
    auto p = data.data() + 5 * i;
    cells[i] = {static_cast<short>(p[0] + 256 * p[1]), p[2], static_cast<signed char>(p[3]), p[4]};
  }
}

double field(double x, double y, auto component) const
{
  const double a = std::clamp(x / 12. + 511.5, 0., 1022.9999), b = std::clamp(y / 12. + 511.5, 0., 1022.9999);
  const int k = int(a) + 1024 * int(b);
  auto row = [&](int i) {
    return std::lerp(double(cells[i].*component), double(cells[i + 1].*component), a - int(a));
  };
  return std::lerp(row(k), row(k + 1024), b - int(b));
}

void localWind(FlightWeather &w, int ticks, int season)
{
  auto &z = systems;
  double x = prior.east, y = prior.south, h = std::max(0., prior.agl), n = w.wind[0], e = w.wind[1];
  double speed = std::hypot(n, e);
  double sun = unit(std::cos((ticks / (240. * 3600.) - 13.) * 3.14159265359 / 12.));
  double convection = sun * (1 - .85 * w.coverage) * (1 - unit(w.rain / 3)) *
                      (season == 3   ? .12
                       : season == 1 ? 1.
                                     : .64);
  double vertical = 0;
  const bool mapped = std::max(std::abs(x), std::abs(y)) < 6144.;
  if (mapped && h > 4 && h < 1800)
  {
    const double plume = field(x - e * h * .13, y + n * h * .13, &Cell::heat) / 80.;
    vertical = convection * plume * (1.9 + .45 * std::sin(elapsed * .26 + x * .007)) * unit((h - 4) / 75) *
               unit((1650 - h) / 600);
  }
  z.thermal = vertical;
  z.wake = 0;
  if (mapped && speed > .2 && h < 500)
  {
    double local = field(x, y, &Cell::height);
    for (double d : {36., 108., 264.})
    {
      double u = x - e * d / speed, v = y + n * d / speed;
      double obstacles = field(u, v, &Cell::rough) / 255.;
      double ridge = unit((field(u, v, &Cell::height) - local) / (d * .70));
      z.wake = std::max(z.wake,
                        speed * (.24 * ridge * std::exp(-h / 146.) + .18 * obstacles * std::exp(-h / 45.)) *
                            unit(h / 6.));
    }
    const double phase = elapsed * 3.1 + x * .041 + y * .027;
    const double rotor = z.wake * (.64 * std::sin(phase) + .36 * std::sin(2.34 * phase));
    w.wind[0] += rotor * .35;
    w.wind[1] -= rotor * .27;
    w.turbulence[0] += rotor * .35;
    w.turbulence[1] -= rotor * .27;
    w.turbulence[2] += rotor;
    vertical -= rotor;
  }
  w.wind[2] -= vertical;
  z.crosswind = w.wind[1] * std::cos(ground->heading / deg) - w.wind[0] * std::sin(ground->heading / deg);
  sim.GetWinds()->SetWindNED(w.wind[0] / ft, w.wind[1] / ft, w.wind[2] / ft);
}

void payload(const TrainerCommand &c)
{
  if (loadedOnce && (prior.running || prior.groundSpeed > .25 || !prior.wow))
    return;
  if (loadedOnce && c.pilot == loaded.pilot && c.passenger == loaded.passenger && c.rear == loaded.rear &&
      c.bags == loaded.bags && c.left == loaded.left && c.right == loaded.right)
    return;
  if (LoadedMass(c) > 2300 * TrainerKg)
    throw std::invalid_argument("Excess payload");
  int kg[] = {c.pilot, c.passenger, c.rear, c.bags};
  for (int i = 0; i < 4; i++)
    sim.SetPropertyValue("inertia/pointmass-weight-lbs[" + std::to_string(i) + "]", kg[i] / TrainerKg);
  for (int i = 0; i < 2; ++i)
    if (!loadedOnce || (i ? c.right != loaded.right : c.left != loaded.left))
      sim.GetPropulsion()->GetTank(i)->SetContents((i ? c.right : c.left) * 6. / TrainerLitre);
  loaded = c;
  loadedOnce = true;
}

void electrical(const TrainerCommand &c, unsigned switches, const FlightInput &stick)
{
  auto &s = systems;
  const bool master = switches & 1, battery = master && !(c.faults & BatteryFault) && s.ah > .05;
  const bool alt =
      master && c.alternator && !(c.faults & AlternatorFault) && prior.running && (battery || s.volts > 20);
  const double available = alt ? 60 * unit((prior.rpm - 650) / 970.) : 0;
  bool key = stick.ignition > 0;
  if (!key)
  {
    starterSeconds = 0;
    hasStarted = false;
  }
  if (prior.running && prior.rpm > 750)
    hasStarted = true;
  const bool request = c.manual ? bool(c.crank) : key && !hasStarted && starterSeconds < 8;
  s.starter = request && prior.rpm < 720 && battery && s.ah > 1.0;
  if (s.starter)
    starterSeconds += dt;
  const bool avionics = c.avionics && !(c.faults & BusFault);
  auto on = [&](int bit) { return bool(switches & (1u << bit)); };
  double amps = 1.1 + (c.alternator ? .9 : 0) + 145 * s.starter + 2.4 * on(18) + 8.7 * on(19);
  constexpr double consumers[] = {1.4, 1.8, 2.1, 2.1, .65, 2.2};
  for (int i = 0; i < 6; i++)
    if (on(6 + i) && !on(12 + i) && ((i != 2 && i != 3) || avionics))
      amps += consumers[i];
  if (avionics)
    amps += .55 + .45 * c.gps + .75 * c.radio + 2.6 * (s.ap > 0);
  if (std::abs(s.flaps - stick.flaps) > .001)
    amps += 5.;
  s.load = battery || available > 0 ? amps : 0;
  s.alternator = std::min(available, s.load + (battery ? std::min(12., (14. - s.ah) * 12.) : 0));
  s.amps = battery ? s.alternator - s.load : 0;
  s.ah = std::clamp(s.ah + dt / 3600 * s.amps * (s.amps > 0 ? .89 : 1.), 0., 14.);
  s.volts = available >= amps ? 28.
            : battery         ? std::clamp(22.2 + 3.1 * s.ah / 14. + s.amps * .026, 0., 28.)
                              : 0.;
  s.avionics = avionics && s.volts >= 21.;
  s.com = s.avionics && c.radio && !(c.faults & RadioFault);
  s.gps = s.avionics && c.gps && !(c.faults & GpsFault);
}

void autopilot(FlightInput &a, const TrainerCommand &c)
{
  auto &s = systems;
  const bool toAirport = c.waypoint == std::size(TrainerFixes);
  if (toAirport && !ground->route.height)
    throw std::invalid_argument("No catalog destination");
  s.waypointEast = toAirport ? ground->route.east : TrainerFixes[c.waypoint][0];
  s.waypointSouth = toAirport ? ground->route.south : TrainerFixes[c.waypoint][1];
  double east = s.waypointEast - prior.east, north = prior.south - s.waypointSouth;
  s.distance = std::hypot(east, north);
  s.bearing = std::fmod(360. + std::atan2(east, north) * deg, 360.);
  if (!c.ap)
    apBlocked = false;
  if (c.ap && (!s.avionics || !prior.running || (c.faults & ServoFault) || (c.ap == 2 && !s.gps) ||
               prior.wow || prior.agl < 25 || prior.airspeed < 26 || s.stall > .2 ||
               std::abs(a.aileron) > .28 || std::abs(a.elevator) > .28 || std::abs(a.rudder) > .35 ||
               std::abs(prior.roll) > 48 || (c.ap == 2 && s.distance < 140)))
    apBlocked = true;
  s.ap = apBlocked ? 0 : c.ap;
  s.bank = 0;
  if (s.ap)
  {
    if (!priorMode)
    {
      apTrim = 0;
      rollServo = a.aileron;
      pitchServo = a.elevator;
    }
    const double course = s.ap == 1 ? c.heading : s.bearing;
    const double track = s.ap == 1 ? prior.heading : property("flight-path/psi-gt-rad") * deg;
    const double angle = std::remainder(course - track, 360.);
    s.bank = std::clamp(angle * 1.35, -22., 22.);
    const double vs = std::clamp((c.altitude - s.msl) * .095, -3., 2.8);
    const double error = prior.vertical - vs;
    apTrim = std::clamp(apTrim + error * .024 * dt, -.40, .32);
    double el = std::clamp(.15 * error + .023 * (prior.pitch - 4) + apTrim, -.58, .44);
    double al = std::clamp(.069 * (s.bank - prior.roll) - .005 * (prior.roll - prevRoll) / dt, -.67, .67);
    a.aileron = rollServo += std::clamp(al - rollServo, -dt, dt);
    a.elevator = pitchServo += std::clamp(el - pitchServo, -dt * .72, dt * .72);
    a.rudder = std::clamp(-s.beta * .025, -.18, .18);
  }
  priorMode = int(s.ap);
  prevRoll = prior.roll;
  s.elevator = a.elevator;
  s.aileron = a.aileron;
  s.rudder = a.rudder;
}

void aerodynamics(const FlightInput &a)
{
  auto &s = systems;
  const double alpha = property("aero/alpha-rad");
  s.alpha = alpha * deg;
  s.beta = property("aero/beta-rad") * deg;
  // Span-height ratio reduces induced drag in ground effect (high wing).
  const double h = 16 * (std::max(0., prior.agl) + 1.05) / 10.92;
  s.induced = h * h / (1 + h * h);
  const double detached =
      unit((alpha - (.261 - .039 * separation)) / .046) * unit((prior.airspeed - 5.) / 9.);
  separation += (detached - separation) * dt * (detached > separation ? 9 : 4);
  s.stall = prior.airspeed > 10 ? unit((alpha - .212) / .068) : 0;
  // Yaw couples to asymmetric separated flow. Opposite rudder or reducing
  // incidence breaks the positive feedback, allowing normal damping to take over.
  const double yaw = property("velocities/r-rad_sec");
  const double cross = -1.6 * a.rudder - .022 * s.beta;
  const double trigger = unit((std::abs(cross) - .16) * 3 + std::abs(rotation) * 2);
  const double drive = trigger * unit((-a.elevator - .12) * 2) * std::tanh(1.65 * yaw + cross);
  rotation += (separation * drive - rotation) * dt * (separation > .55 ? 3.4 : 5.);
  s.spin = rotation;
  sim.SetPropertyValue("trainer/induced", s.induced);
  sim.SetPropertyValue("trainer/separated", separation);
  sim.SetPropertyValue("trainer/spin", rotation);
}

FlightState advance(FlightInput input, const TrainerCommand &c, unsigned switches, double mixture)
{
  auto &s = systems;
  payload(c);
  electrical(c, switches, input);
  autopilot(input, c);
  if (s.volts > 19)
    s.flaps += std::clamp(input.flaps - s.flaps, -dt * .25, dt * .25);
  input.flaps = s.flaps;
  aerodynamics(input);
  auto prop = sim.GetPropulsion();
  auto left = prop->GetTank(0), right = prop->GetTank(1);
  left->SetSelected(c.selector != 3 && c.selector != 1 && !(c.faults & LeftBlocked));
  right->SetSelected(c.selector != 3 && c.selector != 0 && !(c.faults & RightBlocked));
  s.starved = mixture < .01 || !(switches & 4) ||
              !((left->GetSelected() && left->GetContents() > .0001) ||
                (right->GetSelected() && right->GetContents() > .0001));
  oilLoss = unit(oilLoss + dt * ((c.faults & OilLeak) ? .045 : -.025));
  const double damage = std::max(unit((s.cht - 240) / 72), std::max(unit((s.oil - 113) / 22), oilLoss));
  s.heat = unit(s.heat + dt * (damage > .65 ? .045 * damage : -.01));
  if (s.heat >= 1)
    latched = true;
  if (latched && s.heat < .2 && !input.ignition && !prior.running && !c.faults)
    latched = false;
  s.derate = latched ? 1. : .68 * damage;
  input.throttle *= 1. - s.derate;
  sim.SetPropertyValue("propulsion/engine/cooling-factor", c.faults & CoolingFault ? .02 : .81);
  const int mags = input.ignition && !latched && !(c.faults & IgnitionFault) ? c.magnetos : 0;
  auto result = step(input, s.starved ? 0. : mixture, s.starter != 0, mags);
  s.left = left->GetContents() * TrainerLitre / 6;
  s.right = right->GetContents() * TrainerLitre / 6;
  s.flow = prop->GetEngine(0)->GetFuelFlowRateGPH() * TrainerLitre;
  s.mass = property("inertia/weight-lbs") * TrainerKg;
  s.cg = 40 + property("inertia/cg-x-in");
  s.lateral = property("inertia/cg-y-in");
  s.cht = (property("propulsion/engine/cht-degF") - 32) / 1.8;
  s.oil = (property("propulsion/engine/oil-temperature-degF") - 32) / 1.8;
  s.psi = std::max(0., property("propulsion/engine/oil-pressure-psi") * (1 - oilLoss));
  s.power = property("propulsion/engine/power-hp");
  s.msl = sim.GetPropagate()->GetAltitudeASLmeters();
  if (!result.wow)
  {
    airborne += dt;
    sink = std::max(-result.vertical, sink * .966);
    if (airborne > 1. || elapsed - lastImpact > 3.)
      s.impact = 0;
  }
  else
  {
    if (airborne > .035)
    {
      if (elapsed - lastImpact < 2.5)
      {
        ++s.bounces;
        s.impact = std::max(sink, s.impact);
      }
      else
        s.impact = sink;
      lastImpact = elapsed;
    }
    airborne = sink = 0;
  }
  elapsed += dt;
  prior = result;
  return result;
}
