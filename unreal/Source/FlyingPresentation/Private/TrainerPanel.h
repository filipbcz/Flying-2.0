#pragma once
#include "../../../../core_sim/regional_flight/trainer.h"
#include "CoreMinimal.h"

class AFlyingCoreSimAircraftActor;
class APlayerController;

// SKYHAWK5. Pivots come from the actual mesh in build_trainer.py.
namespace TrainerPanel
{
enum EPart : int32
{
  Throttle = 21,
  Mixture,
  Trim,
  Master,
  Ignition,
  Fuel,
  Park,
  FlapsUp,
  FlapsDown,
  Power = 30,
  Dimmers = 36,
  Breakers = 42,
  Left = 48,
  Right = 68,
  Nav = 88,
  Landing = 89,
  Count = 90
};
enum EKey : int32
{
  Heading,
  Speed,
  Altitude,
  Brightness,
  SpeedSource,
  SpeedUnits,
  HeightUnits,
  HeightSource,
  ClimbUnits,
  SyncHeading,
  SyncSpeed,
  SyncAltitude,
  Bugs,
  Reset,
  PageKey
};
enum EPage : int32
{
  FlightPage,
  EnginePage,
  ControlsPage,
  WeatherPage,
  PositionPage,
  ReferencePage,
  PageCount
};
inline int Screen(int Part)
{
  return Part >= Right ? 1 : 0;
}
inline int KeyIndex(int Part)
{
  return (Part - Left) % (Right - Left);
}
const TCHAR *Legend(int Part);
} // namespace TrainerPanel

// Fixed-width recording payload. No cursor coordinates, UObject pointers or native bools.
struct FTrainerPanelState
{
  uint32 Switches = (1u << 0) | (1u << 2) | (1u << 3) | (1u << 6) | (1u << 8) | (1u << 9);
  float Mixture = 1.f;
  float Levels[6] = {1.f, .65f, 1.f, 1.f, .75f, .6f};
  int32 Page[2] = {TrainerPanel::FlightPage, TrainerPanel::EnginePage};
  int32 Heading = 147, Speed = 65, Altitude = 150;
  uint32 Options = 0;

  static uint32 SwitchMask(int Part)
  {
    // Preserve all existing recording bits, including the six breakers.
    return 1u << (Part >= TrainerPanel::Nav ? 18 + Part - TrainerPanel::Nav : Part - TrainerPanel::Master);
  }
  bool IsOn(int Part) const
  {
    return (Switches & SwitchMask(Part)) != 0;
  }
  void Toggle(int Part)
  {
    Switches ^= SwitchMask(Part);
  }
  bool ExteriorPower(int Part) const
  {
    return IsOn(TrainerPanel::Master) && IsOn(Part);
  }
  bool Powered(int Channel) const
  {
    return IsOn(TrainerPanel::Master) && IsOn(TrainerPanel::Power + Channel) &&
           !(Switches & (1u << (12 + Channel)));
  }
  float Output(int Channel) const
  {
    return Powered(Channel) ? Levels[Channel] : 0.f;
  }
  double FuelMixture() const
  {
    return IsOn(TrainerPanel::Fuel) ? Mixture : 0.;
  }
  bool Option(int Key) const
  {
    return (Options & (1u << Key)) != 0;
  }
  bool Valid() const;
  double Height(const FlightState &State) const;
  double Velocity(const FlightState &State) const;
  void MoveFlaps(FlightInput &C, int Direction) const;
  FTransform Motion(int Part, const FlightInput &C, bool Pressed) const;
};
static_assert(sizeof(FTrainerPanelState) == 56 && std::is_trivially_copyable_v<FTrainerPanelState>);

class FTrainerPanel
{
public:
  FTrainerPanelState State;
  TrainerState Instruments{};
  bool ManualStart = false;
  FTrainerPanelState PoweredState() const
  {
    auto Display = State;
    if (Instruments.volts < 19.)
      Display.Switches &= ~1u;
    if (!Instruments.avionics)
      Display.Switches &= ~((1u << 8) | (1u << 9));
    return Display;
  }
  bool Active = false;
  int32 Held = INDEX_NONE;
  bool OwnsThrottle = false;
  void SetActive(AFlyingCoreSimAircraftActor &Aircraft, APlayerController &PC, bool Enable);
  void Update(AFlyingCoreSimAircraftActor &Aircraft, APlayerController &PC, FlightInput &Controls,
              const FlightState &Flight);
  void Exercise(APlayerController &PC, int Step);

private:
  FVector2D Cursor = FVector2D::ZeroVector;
  FVector2D Centers[TrainerPanel::Count]{}, Radii[TrainerPanel::Count]{};
  double Accumulated = 0;
  bool Moved = false;
  int32 Pick(const FVector2D &Point) const;
  void Adjust(int Part, double Steps, FlightInput &C);
  void Click(int Part, FlightInput &C, const FlightState &Flight);
  FString Hint(int Part, const FlightInput &C) const;
};
