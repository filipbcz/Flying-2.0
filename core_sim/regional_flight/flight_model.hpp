#pragma once
#include "trainer.h"
#include <filesystem>
#include <models/propulsion/FGTank.h>
#include "flying/core_sim/weather.hpp"
#include <FGFDMExec.h>
#include <algorithm>
#include <array>
#include <cmath>
#include <fstream>
#include <initialization/FGInitialCondition.h>
#include <input_output/FGGroundCallback.h>
#include <memory>
#include <models/FGFCS.h>
#include <models/FGGroundReactions.h>
#include <models/FGInertial.h>
#include <models/FGLGear.h>
#include <models/FGPropagate.h>
#include <models/FGPropulsion.h>
#include <models/atmosphere/FGWinds.h>
#include <models/propulsion/FGEngine.h>
#include <vector>

namespace flying::core_sim
{
using namespace JSBSim;
constexpr double ft = .3048;
struct Point
{
  float x, y, z;
};
struct Face
{
  unsigned a, b, c;
};
struct Sample
{
  double z, dx, dy;
  bool runway;
};
using Vec = FGColumnVector3;

struct Surface final : FGGroundCallback
{
  FlightRoute route{};
  Vec origin, east, south, up;
  std::vector<Point> vertices;
  std::vector<Face> faces;
  // 40 m bins, runway takes priority over terrain.
  static constexpr int width = 500;
  std::vector<std::vector<unsigned>> bins{width * width};
  unsigned runwayStart{};
  // Old survey files have no spawn record. Location files carry an explicit
  // wheel position and true heading in the same tangent frame as their mesh.
  double heading = 146.979216, spawnX = -161 * std::sin(heading * 3.141592653589793 / 180),
         spawnY = 161 * std::cos(heading * 3.141592653589793 / 180);
  static int cell(double x)
  {
    return std::clamp(int(250 + x / 40), 0, width - 1);
  }
  Surface(const char *path, const char *sha)
  {
    std::ifstream in(path, std::ios::binary);
    in.exceptions(std::ios::failbit | std::ios::badbit);
    auto read = [&](auto *dest, size_t n) { in.read(reinterpret_cast<char *>(dest), sizeof(*dest) * n); };
    char hash[64];
    read(hash, 64);
    if (std::string(hash, 64) != sha)
      throw std::runtime_error("Regional package mismatch");
    for (auto v : {&origin, &east, &south, &up})
    {
      double xyz[3];
      read(xyz, 3);
      *v = Vec(xyz[0], xyz[1], xyz[2]);
    }
    bool hasSpawn = false;
    for (int layer = 0; layer < 3; layer++)
    {
      unsigned size[2];
      read(size, 2);
      const unsigned start = vertices.size(), first = faces.size();
      if (layer == 1 && !size[0] && !size[1])
      {
        hasSpawn = true;
        continue;
      }
      if (size[0] > 4000000 || size[1] > 8000000 || !size[1])
        throw std::runtime_error("Invalid mesh size");
      if (layer == 2)
        runwayStart = first;
      vertices.resize(start + size[0]);
      faces.resize(first + size[1]);
      read(vertices.data() + start, size[0]);
      read(faces.data() + first, size[1]);
      if (layer == 0)
        in.seekg(8 * size[0], std::ios::cur);
      for (unsigned i = first; i < faces.size(); ++i)
      {
        auto &f = faces[i];
        if (std::max({f.a, f.b, f.c}) >= size[0])
          throw std::runtime_error("Bad mesh face");
        f.a += start;
        f.b += start;
        f.c += start;
        auto a = vertices[f.a], b = vertices[f.b], c = vertices[f.c];
        for (int y = cell(std::min({a.y, b.y, c.y})); y <= cell(std::max({a.y, b.y, c.y})); ++y)
          for (int x = cell(std::min({a.x, b.x, c.x})); x <= cell(std::max({a.x, b.x, c.x})); ++x)
            bins[y * width + x].push_back(i);
      }
    }
    if (hasSpawn)
    {
      read(&spawnX, 1);
      read(&spawnY, 1);
      read(&heading, 1);
      if (!(std::abs(spawnX) < 8000 && std::abs(spawnY) < 8000 && heading >= 0 && heading < 360))
        throw std::runtime_error("Invalid runway spawn record");
    }
  }
  Sample sample(double x, double y) const
  {
    const auto &bin = bins[cell(y) * width + cell(x)];
    for (auto it = bin.rbegin(); it != bin.rend(); ++it)
    {
      auto f = faces[*it];
      auto a = vertices[f.a], b = vertices[f.b], c = vertices[f.c];
      double bx = b.x - a.x, by = b.y - a.y, cx = c.x - a.x, cy = c.y - a.y;
      double det = bx * cy - cx * by;
      if (std::abs(det) < 1e-10)
        continue;
      double u = ((x - a.x) * cy - (y - a.y) * cx) / det;
      if (u < -1e-7 || u > 1.0000001)
        continue;
      double v = ((y - a.y) * bx - (x - a.x) * by) / det;
      if (v < -1e-7 || u + v > 1.0000001)
        continue;
      double bz = b.z - a.z, cz = c.z - a.z;
      return {a.z + bz * u + cz * v, (bz * cy - cz * by) / det, (cz * bx - bz * cx) / det,
              *it >= runwayStart};
    }
    // Prefer detailed terrain and runway contact wherever the pilot has a triangle.
    // The catalog sampler uses the same verified grid as the streamed visual mesh.
    double z, zx, zy;
    if (route.height && route.height(route.context, x, y, &z))
    {
      const auto dx = route.height(route.context, x + 2, y, &zx) ? (zx - z) / 2. : 0.;
      const auto dy = route.height(route.context, x, y + 2, &zy) ? (zy - z) / 2. : 0.;
      return {z, dx, dy, false};
    }
    throw std::runtime_error("Outside installed flight surface");
  }
  Vec local(const FGLocation &pos) const
  {
    Vec d = static_cast<const Vec &>(pos) * ft - origin;
    return Vec(DotProduct(d, east), DotProduct(d, south), DotProduct(d, up));
  }
  double GetAGLevel(double, const FGLocation &pos, FGLocation &contact, Vec &normal, Vec &v,
                    Vec &w) const override
  {
    auto p = local(pos);
    auto surface = sample(p(1), p(2));
    normal = up - east * surface.dx - south * surface.dy;
    normal.Normalize();
    v.InitMatrix();
    w.InitMatrix();
    contact.SetEllipse(6378137. / ft, 6356752.314245 / ft);
    double h = (p(3) - surface.z) / ft;
    contact = static_cast<const Vec &>(pos) - up * h;
    return h;
  }
};

struct Flight
{
  FGFDMExec sim;
  Surface *ground;
  Flight(const char *root, const char *surface, const char *sha)
  {
    sim.SetDebugLevel(0);
    sim.SetRootDir(SGPath(root));
    sim.SetAircraftPath(SGPath("aircraft"));
    sim.SetEnginePath(SGPath("engine"));
    sim.SetSystemsPath(SGPath("systems"));
    sim.Setdt(1. / 240);
    if (!sim.LoadModel("flying_trainer_one", true))
      throw std::runtime_error("Cannot load Flying Trainer One");
    auto terrain = std::make_unique<Surface>(surface, sha);
    ground = terrain.get();
    readAir(surface);
    const double heading = ground->heading;
    double rad = heading * 3.141592653589793 / 180;
    const double x = ground->spawnX, y = ground->spawnY;
    auto s = ground->sample(x, y);
    if (!s.runway)
      throw std::runtime_error("Spawn outside strip");
    FGLocation start;
    start.SetEllipse(6378137. / ft, 6356752.314245 / ft);
    start = (ground->origin + ground->east * x + ground->south * y + ground->up * (s.z + .95)) * (1 / ft);
    auto ic = sim.GetIC();
    ic->SetGeodLatitudeDegIC(start.GetGeodLatitudeDeg());
    ic->SetLongitudeDegIC(start.GetLongitudeDeg());
    ic->SetAltitudeASLFtIC(start.GetGeodAltitude());
    ic->SetPsiDegIC(heading);
    ic->SetPhiDegIC(-atan(s.dx * cos(rad) + s.dy * sin(rad)) * 180 / 3.141592653589793);
    ic->SetThetaDegIC(-1.6);
    ic->SetUBodyFpsIC(0);
    ic->SetVBodyFpsIC(0);
    ic->SetWBodyFpsIC(0);
    sim.GetInertial()->SetGroundCallback(terrain.release());
    if (!sim.RunIC())
      throw std::runtime_error("JSBSim initialisation failed");
  }
  // Interpolate at simulation frequency, including during accelerated input replay.
  // The preset travels with each control sample, independent of the render frame.
  struct Sky
  {
    double visibility, cover, base, depth, rain, wet, humidity, north, east, gust;
  };
  static constexpr Sky skies[] = {{30000, 0, 1500, 1000, 0, 0, .50, 0, 0, 0},
                                  {22000, .48, 1320, 1200, 0, 0, .60, 2.6, -1.1, .14},
                                  {4200, .98, 960, 1600, 9, .34, .94, 4.2, -2.5, .42},
                                  {650, .80, 840, 640, 0, .16, .99, .35, -.15, 0},
                                  {2500, 1, 800, 2850, 20, .75, .98, 4.5, 7.79, 1.3},
                                  {14000, .4, 1100, 850, 3, .24, .82, 2.6, 1.5, .20},
                                  {3000, .95, 800, 1450, 6, .45, .96, -3.06, 2.57, .35}};
  static_assert(std::size(skies) == static_cast<unsigned>(FlightSky::Count));
  Sky previous = skies[0], current = skies[0];
  unsigned target = 0;
  FlightClimate last{};
  int duration = 600;
  int blendStep = 600;
  WeatherScenario scenario;
  void set_weather(FlightSky preset, FlightWeather &result, const FlightClimate &settings = {})
  {
    if (preset >= FlightSky::Count)
      throw std::invalid_argument("Invalid flight sky");
    if (!settings.Valid())
      throw std::invalid_argument("Invalid flight climate");
    if (target != static_cast<unsigned>(preset) || settings.manual != last.manual ||
        (settings.manual && (settings.speed != last.speed || settings.direction != last.direction ||
                             settings.cover != last.cover || settings.precip != last.precip ||
                             settings.base != last.base || settings.range != last.range)))
    {
      previous = current;
      target = static_cast<unsigned>(preset);
      blendStep = 0;
      duration = settings.evolving ? 240 * 35 : 600;
      last = settings;
    }
    Sky end = skies[target];
    if (settings.manual)
    {
      const auto a = settings.direction * 0.17453292519943295;
      end.north = -settings.speed * std::cos(a);
      end.east = -settings.speed * std::sin(a);
      end.cover = settings.cover * .01;
      end.base = settings.base * 50.;
      end.rain = settings.precip;
      end.wet = std::min(.8, settings.precip * .045);
      end.visibility = settings.range * 250.;
      end.gust = std::min(1.6, settings.speed * .054 + settings.precip * .03);
      end.humidity = std::clamp(.5 + .32 * end.cover + .024 * end.rain, .4, .99);
    }
    blendStep = std::min(blendStep + 1, duration);
    const double t = double(blendStep) / duration;
    const double blend = t * t * (3. - 2. * t);
    auto mix = [&](double Sky::*field) { return std::lerp(previous.*field, end.*field, blend); };
    current = {mix(&Sky::visibility), mix(&Sky::cover), mix(&Sky::base),     mix(&Sky::depth),
               mix(&Sky::rain),       mix(&Sky::wet),   mix(&Sky::humidity), mix(&Sky::north),
               mix(&Sky::east),       mix(&Sky::gust)};
    auto p = sim.GetPropagate();
    scenario.visibility_m = current.visibility;
    scenario.relative_humidity_norm = current.humidity;
    scenario.surface_wind = {410., {current.north, current.east, 0}};
    scenario.wind_aloft = {1600., {current.north * 1.6, current.east * 1.6, 0}};
    scenario.cloud = {current.base, current.base + current.depth, current.cover};
    const bool snow = settings.season == 3 || (preset == FlightSky::Snow && !settings.manual);
    scenario.precipitation = {snow ? 0. : current.rain, snow ? current.rain : 0., current.wet};
    scenario.turbulence.intensity_mps = current.gust;
    const auto sample = sample_weather(scenario, p->GetLatitudeDeg(), p->GetLongitudeDeg(),
                                       p->GetAltitudeASLmeters(), sim.GetSimTime());
    const auto w = sample.wind_ned_mps, turb = sample.turbulence_ned_mps;
    sim.GetWinds()->SetWindNED(w.x / ft, w.y / ft, w.z / ft);
    friction = sample.runway_friction_scale;
    const auto &air = sample.atmosphere;
    result = {{w.x, w.y, w.z},
              {turb.x, turb.y, turb.z},
              sample.visibility_m,
              sample.cloud_coverage_norm,
              current.base,
              current.depth,
              sample.precipitation_rate_mmph,
              sample.surface_wetness_norm,
              friction,
              air.relative_humidity_norm,
              air.static_pressure_pa,
              air.temperature_k,
              air.density_kgpm3};
  }
#include "trainer.inl"
  double friction = 1.;
  FlightState step(const FlightInput &c, double mixture = 1., bool starterPower = true, int mags = -1)
  {
    auto fcs = sim.GetFCS();
    auto prop = sim.GetPropulsion();
    prop->SetMagnetos(mags >= 0 ? mags : (c.ignition ? 3 : 0));
    prop->SetStarter(mags >= 0 ? starterPower
                               : starterPower && mixture > 0. && c.ignition &&
                                     sim.GetPropertyValue("propulsion/engine/engine-rpm") < 720);
    fcs->SetMixtureCmd(0, c.ignition ? mixture : 0.);
    fcs->SetThrottleCmd(0, c.throttle);
    fcs->SetThrottlePos(0, c.throttle);
    fcs->SetMixturePos(0, c.ignition ? mixture : 0.);
    fcs->SetDeCmd(c.elevator);
    fcs->SetDaCmd(c.aileron);
    fcs->SetDrCmd(c.rudder);
    fcs->SetDfCmd(c.flaps);
    const auto speed = std::abs(sim.GetPropagate()->GetVel(1)) * ft;
    sim.SetPropertyValue("fcs/steer-cmd-norm", -c.rudder / (1 + speed * .16));
    const auto here = ground->local(sim.GetPropagate()->GetLocation());
    const bool strip = ground->sample(here(1), here(2)).runway;
    for (int i = 0; i < 3; i++)
    {
      const std::string unit = "gear/unit[" + std::to_string(i) + "]/";
      sim.SetPropertyValue(unit + "rolling_friction-factor", strip ? 1. : 2.2);
      sim.SetPropertyValue(unit + "static-friction-factor", friction * (strip ? 1. : .75));
    }
    sim.SetPropertyValue("fcs/elevator-trim-cmd-norm", c.trim);
    sim.SetPropertyValue("fcs/left-brake-cmd-norm", c.brakeLeft);
    sim.SetPropertyValue("fcs/right-brake-cmd-norm", c.brakeRight);
    if (!sim.Run())
      throw std::runtime_error("JSBSim step failed");
    auto p = sim.GetPropagate();
    auto pos = ground->local(p->GetLocation());
    auto s = ground->sample(pos(1), pos(2));
    const auto &m = p->GetTb2ec();
    auto velocity = p->GetTl2ec() * p->GetVel() * ft;
    return {pos(1),
            pos(2),
            pos(3),
            p->GetEulerDeg(1),
            p->GetEulerDeg(2),
            p->GetEulerDeg(3),
            sim.GetPropertyValue("velocities/vc-kts") * .514444,
            -p->GetVel(3) * ft,
            sim.GetPropertyValue("propulsion/engine/engine-rpm"),
            double(sim.GetGroundReactions()->GetWOW()),
            double(s.runway),
            pos(3) - s.z,
            hypot(p->GetVel(1), p->GetVel(2)) * ft,
            double(prop->GetEngine(0)->GetRunning()),
            {p->GetLocation(1) * ft, p->GetLocation(2) * ft, p->GetLocation(3) * ft},
            {velocity(1), velocity(2), velocity(3)},
            {m(1, 1), m(2, 1), m(3, 1)},
            {m(1, 2), m(2, 2), m(3, 2)},
            {sim.GetGroundReactions()->GetGearUnit(0)->GetCompLen() * ft,
             sim.GetGroundReactions()->GetGearUnit(1)->GetCompLen() * ft,
             sim.GetGroundReactions()->GetGearUnit(2)->GetCompLen() * ft}};
  }
};
} // namespace flying::core_sim
