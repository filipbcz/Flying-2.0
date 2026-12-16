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
