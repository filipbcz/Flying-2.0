// Ground and airborne initial conditions for the test library only.
#include "flight_model.hpp"
extern "C" __declspec(dllexport) void TestCharge(void *ctx, double ampHours)
{
  static_cast<flying::core_sim::Flight *>(ctx)->systems.ah = ampHours;
}

extern "C" __declspec(dllexport) int TestStart(void *ctx, const TrainerCommand *command, double agl,
                                               double cas, double angle, double path, int running,
                                               double flaps)
{
  try
  {
    auto &flight = *static_cast<flying::core_sim::Flight *>(ctx);
    auto &sim = flight.sim;
    flight.payload(*command);
    auto ic = sim.GetIC();
    ic->SetAltitudeAGLFtIC(agl / flying::core_sim::ft);
    ic->SetPhiDegIC(0);
    ic->SetThetaDegIC(angle + path);
    ic->SetVcalibratedKtsIC(cas);
    ic->SetFlightPathAngleDegIC(path);
    ic->SetAlphaDegIC(angle);
    flight.systems.flaps = flaps;
    sim.GetFCS()->SetDfCmd(flaps);
    if (!sim.RunIC())
      return 0;
    if (running)
    {
      sim.GetFCS()->SetThrottleCmd(0, .8);
      sim.GetFCS()->SetMixtureCmd(0, 1.);
      sim.GetPropulsion()->InitRunning(0);
    }
    flight.prior.agl = agl;
    flight.prior.airspeed = cas * .514444;
    return 1;
  }
  catch (...)
  {
    return 0;
  }
}
