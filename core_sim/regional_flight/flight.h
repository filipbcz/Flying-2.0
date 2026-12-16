#pragma once

// ABI between the Win64 editor and the private, separately built CoreSim module.
// All positions in package-local east/south/up metres, angles in degrees.
enum class FlightSky : unsigned char
{
  Clear,
  Scattered,
  Rain,
  Fog,
  Storm,
  Showers,
  Snow,
  Count
};
// Compact per-step settings. Values are physical units except for wind
// direction (10 degrees), cloud base (50 m MSL), and visibility (250 m).
struct FlightClimate
{
  unsigned char speed = 0, direction = 0, cover = 0, base = 30, precip = 0, range = 120;
  unsigned char season = 1, evolving = 0, detail = 0, manual = 0;
  bool Valid() const
  {
    return speed <= 18 && direction < 36 && cover <= 100 && base >= 10 && base <= 80 && precip <= 25 &&
           range >= 1 && range <= 160 && season <= 3 && evolving <= 1 && detail <= 1 && manual <= 1;
  }
};
static_assert(sizeof(FlightClimate) == 10);
inline constexpr FlightClimate FlightPresets[] = {{},
                                                  {3, 16, 48, 26, 0, 88},
                                                  {5, 15, 98, 19, 9, 17},
                                                  {0, 16, 80, 17, 0, 3},
                                                  {9, 24, 100, 16, 20, 10},
                                                  {3, 21, 40, 22, 3, 56},
                                                  {4, 32, 95, 16, 6, 12, 3}};
static_assert(sizeof(FlightPresets) / sizeof(FlightClimate) == static_cast<unsigned>(FlightSky::Count));
struct FlightWeather
{
  double wind[3], turbulence[3];
  double visibility, coverage, base, depth, rain, wetness, friction;
  double humidity, pressure, temperature, density;
};
struct FlightInput
{
  double throttle, elevator, aileron, rudder, brakeLeft, brakeRight, flaps, trim, ignition;
};
struct FlightState
{
  double east, south, up, roll, pitch, heading, airspeed, vertical, rpm, wow, runway, agl, groundSpeed,
      running;
  double ecef[3], velocity[3], forward[3], right[3], gear[3];
};
#ifdef FLIGHT_EXPORT
#define FLIGHT_API extern "C" __declspec(dllexport)
#else
#define FLIGHT_API extern "C"
#endif
FLIGHT_API void *OpenFlight(const char *root, const char *surface, const char *manifest, char *error);
// Optional catalog support, scoped to a single flight. Coordinates use the detailed
// scene's east/south/up tangent frame in metres. Failure means no installed terrain.
using FlightHeight = bool (*)(void *, double, double, double *);
struct FlightRoute
{
  void *context = nullptr;
  FlightHeight height = nullptr;
  double latitude = 0, longitude = 0, altitude = 0, heading = 0;
  bool airborne = false;
  double east = 0, south = 0;
};
FLIGHT_API int SetFlightRoute(void *context, const FlightRoute *route);
FLIGHT_API int StepFlight(void *context, const FlightInput *controls, FlightState *state);
FLIGHT_API int StepWeatherFlight(void *context, const FlightInput *controls, FlightState *state,
                                 FlightSky preset, FlightWeather *weather);
// Additional controls for interactive flights. Preserve the circuit generator's original ABI.
FLIGHT_API int StepPanelFlight(void *context, const FlightInput *controls, FlightState *state,
                               FlightSky preset, FlightWeather *weather, double mixture, int starterPower);
FLIGHT_API int StepClimateFlight(void *context, const FlightInput *controls, FlightState *state,
                                 FlightSky preset, FlightWeather *weather, double mixture, int starterPower,
                                 const FlightClimate *climate);
FLIGHT_API int ReadStick(int device, double *axes);
// Read the current shaft power separately to preserve the FlightState replay ABI.
FLIGHT_API double FlightPowerHP(void *context);
FLIGHT_API void CloseFlight(void *context);
