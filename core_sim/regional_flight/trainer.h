#pragma once
#include "flight.h"

// Versioned, fixed-width input payload for the recorder. Derived states are never recorded as commands.
enum TrainerFault : unsigned
{
  BatteryFault = 1,
  AlternatorFault = 2,
  BusFault = 4,
  LeftBlocked = 8,
  RightBlocked = 16,
  OilLeak = 32,
  CoolingFault = 64,
  IgnitionFault = 128,
  GpsFault = 256,
  RadioFault = 512,
  ServoFault = 1024
};
struct TrainerCommand
{
  int pilot = 80, passenger = 0, rear = 0, bags = 0, left = 56, right = 56; // kg, usable litres
  int selector = 2, alternator = 1, avionics = 1, magnetos = 3, manual = 0, crank = 0;
  int ap = 0, heading = 147, altitude = 600, waypoint = 0, com = 123450, standby = 118000, volume = 6;
  unsigned faults = 0;
  int gps = 1, radio = 1;
  unsigned transmission = 0;
  bool Valid() const
  {
    return pilot >= 40 && pilot <= 140 && passenger >= 0 && passenger <= 140 && rear >= 0 && rear <= 200 &&
           bags >= 0 && bags <= 54 && left >= 0 && left <= 75 && right >= 0 && right <= 75 && selector >= 0 &&
           selector <= 3 && unsigned(alternator) <= 1 && unsigned(avionics) <= 1 && unsigned(magnetos) <= 3 &&
           unsigned(manual) <= 1 && unsigned(crank) <= 1 && unsigned(ap) <= 2 && unsigned(heading) < 360 &&
           altitude >= 400 && altitude <= 4000 && unsigned(waypoint) < 5 && com >= 118000 && com <= 136975 &&
           standby >= 118000 && standby <= 136975 && unsigned(volume) <= 10 && faults < 2048 &&
           unsigned(gps) <= 1 && unsigned(radio) <= 1;
  }
};
static_assert(sizeof(TrainerCommand) == 92);
struct TrainerState
{
  double left = 0, right = 0, flow = 0, mass = 0, cg = 0, lateral = 0, ah = 14, volts = 0, amps = 0, load = 0,
         alternator = 0;
  double cht = 0, oil = 0, psi = 0, heat = 0, derate = 0, alpha = 0, beta = 0, stall = 0, spin = 0,
         induced = 1;
  double thermal = 0, wake = 0, crosswind = 0, impact = 0, bounces = 0, ap = 0, bearing = 0, distance = 0,
         msl = 0;
  double avionics = 0, gps = 0, com = 0, starter = 0, starved = 0, power = 0, aileron = 0, elevator = 0,
         rudder = 0, flaps = 0;
  double bank = 0, waypointEast = 0, waypointSouth = 0;
};
static_assert(sizeof(TrainerState) == 43 * sizeof(double));
inline constexpr int TrainerFixes[][2] = {{0, 0}, {-1800, -2750}, {-3200, 1300}, {2800, 2600}, {2600, -2500}};
inline constexpr double TrainerKg = 0.45359237, TrainerLitre = 3.785411784;
inline double LoadedMass(const TrainerCommand &c)
{
  return 1393 * TrainerKg + c.pilot + c.passenger + c.rear + c.bags +
         (c.left + c.right) * 6 * TrainerKg / TrainerLitre;
}
FLIGHT_API int StepTrainer(void *context, const FlightInput *controls, FlightState *state, FlightSky preset,
                           FlightWeather *weather, double mixture, unsigned switches,
                           const FlightClimate *climate, const TrainerCommand *command, TrainerState *systems,
                           int clockTicks);
