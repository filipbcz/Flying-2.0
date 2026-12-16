#include "flight_model.hpp"
// clang-format off
#include <windows.h>
#include <mmsystem.h>
// clang-format on
int ReadStick(int device, double *axes)
{
  JOYINFOEX joy{};
  joy.dwSize = sizeof joy;
  joy.dwFlags = JOY_RETURNALL;
  if (joyGetPosEx(device, &joy) != JOYERR_NOERROR)
    return 0;
  int index = 0;
  for (auto raw : {joy.dwXpos, joy.dwYpos, joy.dwZpos, joy.dwRpos, joy.dwUpos, joy.dwVpos})
    axes[index++] = double(raw) / 32767.5 - 1.;
  return 1;
}
using flying::core_sim::Flight;
void *OpenFlight(const char *root, const char *surface, const char *sha, char *error)
{
  try
  {
    return new Flight(root, surface, sha);
  }
  catch (const std::exception &e)
  {
    snprintf(error, 512, "%s", e.what());
  }
  catch (...)
  {
    snprintf(error, 512, "Unknown flight model error");
  }
  return nullptr;
}
int SetFlightRoute(void *ctx, const FlightRoute *route)
{
  if (!ctx || !route || !route->height || !std::isfinite(route->east) || !std::isfinite(route->south))
    return 0;
  try
  {
    auto &flight = *static_cast<Flight *>(ctx);
    flight.ground->route = *route;
    if (!route->airborne)
      return 1;
    auto &sim = flight.sim;
    auto ic = sim.GetIC();
    ic->SetGeodLatitudeDegIC(route->latitude);
    ic->SetLongitudeDegIC(route->longitude);
    ic->SetAltitudeASLFtIC(route->altitude / flying::core_sim::ft);
    ic->SetPsiDegIC(route->heading);
    ic->SetPhiDegIC(0);
    ic->SetThetaDegIC(2);
    ic->SetVcalibratedKtsIC(86);
    ic->SetFlightPathAngleDegIC(0);
    ic->SetAlphaDegIC(2);
    if (!sim.RunIC())
      return 0;
    sim.GetFCS()->SetThrottleCmd(0, .69);
    sim.GetFCS()->SetMixtureCmd(0, 1.);
    sim.GetPropulsion()->InitRunning(0);
    auto point = flight.ground->local(sim.GetPropagate()->GetLocation());
    auto &prior = flight.prior;
    prior.east = point(1);
    prior.south = point(2);
    prior.up = point(3);
    prior.agl = point(3) - flight.ground->sample(point(1), point(2)).z;
    prior.heading = route->heading;
    prior.airspeed = 86 * .514444;
    prior.running = 1;
    prior.rpm = sim.GetPropertyValue("propulsion/engine/engine-rpm");
    flight.systems.msl = route->altitude;
    flight.hasStarted = true;
    return prior.agl > 1.5;
  }
  catch (...)
  {
    return 0;
  }
}
int StepFlight(void *ctx, const FlightInput *c, FlightState *state)
{
  try
  {
    *state = static_cast<Flight *>(ctx)->step(*c);
    return 1;
  }
  catch (...)
  {
    return 0;
  }
}
int StepWeatherFlight(void *ctx, const FlightInput *c, FlightState *state, FlightSky preset,
                      FlightWeather *weather)
{
  try
  {
    static_cast<Flight *>(ctx)->set_weather(preset, *weather);
    return StepFlight(ctx, c, state);
  }
  catch (...)
  {
    return 0;
  }
}
int StepPanelFlight(void *ctx, const FlightInput *c, FlightState *state, FlightSky preset,
                    FlightWeather *weather, double mixture, int starterPower)
{
  return StepClimateFlight(ctx, c, state, preset, weather, mixture, starterPower, nullptr);
}
int StepClimateFlight(void *ctx, const FlightInput *c, FlightState *state, FlightSky preset,
                      FlightWeather *weather, double mixture, int starterPower, const FlightClimate *climate)
{
  try
  {
    auto *flight = static_cast<Flight *>(ctx);
    if (!(mixture >= 0. && mixture <= 1.))
      return 0;
    flight->set_weather(preset, *weather, climate ? *climate : FlightClimate{});
    *state = flight->step(*c, mixture, starterPower != 0);
    return 1;
  }
  catch (...)
  {
    return 0;
  }
}
int StepTrainer(void *ctx, const FlightInput *controls, FlightState *state, FlightSky preset,
                FlightWeather *weather, double mixture, unsigned switches, const FlightClimate *climate,
                const TrainerCommand *command, TrainerState *systems, int clockTicks)
{
  if (!ctx || !controls || !state || !weather || !climate || !command || !systems || !command->Valid() ||
      !(mixture >= 0 && mixture <= 1) || clockTicks < 0 || clockTicks >= 86400 * 240)
    return 0;
  try
  {
    auto &flight = *static_cast<Flight *>(ctx);
    if (flight.cells.empty())
      return 0;
    flight.set_weather(preset, *weather, *climate);
    flight.localWind(*weather, clockTicks, climate->season);
    *state = flight.advance(*controls, *command, switches, mixture);
    *systems = flight.systems;
    return 1;
  }
  catch (const std::exception &error)
  {
    fprintf(stderr, "StepTrainer: %s\n", error.what());
    return 0;
  }
  catch (...)
  {
    return 0;
  }
}
double FlightPowerHP(void *ctx)
{
  try
  {
    return static_cast<Flight *>(ctx)->sim.GetPropertyValue("propulsion/engine/power-hp");
  }
  catch (...)
  {
    return 0.;
  }
}
void CloseFlight(void *ctx)
{
  delete static_cast<Flight *>(ctx);
}
