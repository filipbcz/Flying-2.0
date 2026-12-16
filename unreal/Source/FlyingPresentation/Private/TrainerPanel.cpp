#include "TrainerPanel.h"
#include "Camera/CameraComponent.h"
#include "Engine/Texture.h"
#include "FlyingCoreSimAircraftActor.h"
#include "FlyingFlightHUD.h"
#include "GameFramework/PlayerController.h"
#include "GameFramework/PlayerInput.h"
#include "InputKeyEventArgs.h"
#include "flying/core_sim/selected_package.hpp"

namespace P = TrainerPanel;

const TCHAR *TrainerPanel::Legend(int Part)
{
  static const TCHAR *Names[] = {TEXT("THR"),  TEXT("MIX"), TEXT("TRIM"), TEXT("BAT"), TEXT("IGN"),
                                 TEXT("FUEL"), TEXT("BRK"), TEXT("UP"),   TEXT("DN"),  TEXT("DIM"),
                                 TEXT("CAB"),  TEXT("PFD"), TEXT("MFD"),  TEXT("MAP"), TEXT("FLD")};
  static const TCHAR *Bezel[] = {TEXT("HDG"), TEXT("SPD"), TEXT("ALT"), TEXT("BRT"), TEXT("GS"),
                                 TEXT("KT"),  TEXT("FT"),  TEXT("AGL"), TEXT("V/S"), TEXT("HDG"),
                                 TEXT("SPD"), TEXT("ALT"), TEXT("BUG"), TEXT("RST"), TEXT("PFD"),
                                 TEXT("ENG"), TEXT("CTL"), TEXT("WX"),  TEXT("POS"), TEXT("REF")};
  static_assert(UE_ARRAY_COUNT(Bezel) == Right - Left);
  if (Part >= Nav)
    return Part == Nav ? TEXT("NAV") : TEXT("LDG");
  if (Part >= Left)
    return Bezel[KeyIndex(Part)];
  if (Part >= Power)
    return Names[Power - Throttle + (Part - Power) % 6];
  return Names[Part - Throttle];
}

bool FTrainerPanelState::Valid() const
{
  if (!(Mixture >= 0 && Mixture <= 1) || Heading < 0 || Heading >= 360 || Speed < 0 || Speed > 250 ||
      Altitude < -500 || Altitude > 10000)
    return false;
  for (float V : Levels)
    if (!(V >= 0 && V <= 1))
      return false;
  for (int V : Page)
    if (V < 0 || V >= P::PageCount)
      return false;
  return true;
}

double FTrainerPanelState::Height(const FlightState &Flight) const
{
  return Option(P::HeightSource)
             ? Flight.up + flying::core_sim::selected_package_runtime().current().origin_height_m
             : Flight.agl;
}
double FTrainerPanelState::Velocity(const FlightState &Flight) const
{
  return Option(P::SpeedSource) ? Flight.groundSpeed : Flight.airspeed;
}

void FTrainerPanelState::MoveFlaps(FlightInput &C, int Direction) const
{
  if (!IsOn(P::Master))
    return;
  if (Direction == 0)
    C.flaps = C.flaps < .2 ? .4 : C.flaps < .9 ? 1. : 0.;
  else if (Direction > 0)
    C.flaps = C.flaps < .2 ? .4 : 1.;
  else
    C.flaps = C.flaps > .9 ? .4 : 0.;
}

// Transform relative to the exported pivots. Picking and rendering use the same motion.
FTransform FTrainerPanelState::Motion(int Part, const FlightInput &C, bool Pressed) const
{
  double Distance = 0, Angle = 0;
  FQuat Rotation = FQuat::Identity;
  if (Part <= P::Trim)
  {
    const double Value = Part == P::Throttle ? C.throttle : Part == P::Mixture ? Mixture : (C.trim + 1.) * .5;
    Distance = 3.2 * Value;
    if (Part == P::Trim)
      Angle = C.trim * 150;
  }
  else if (Part < P::Dimmers || Part >= P::Nav)
  {
    const bool On = Part == P::Ignition                          ? C.ignition > .5
                    : Part == P::FlapsUp || Part == P::FlapsDown ? Pressed
                                                                 : IsOn(Part);
    Rotation = FQuat(FVector::RightVector, FMath::DegreesToRadians(On ? 19. : -19.));
  }
  else if (Part < P::Breakers)
    Angle = Levels[Part - P::Dimmers] * 260. - 130.;
  else if (Part < P::Left)
    Distance = Switches & (1u << (12 + Part - P::Breakers)) ? -.85 : 0.;
  else
  {
    switch (P::KeyIndex(Part))
    {
    case P::Heading:
      Angle = Heading;
      break;
    case P::Speed:
      Angle = Speed * 2.35;
      break;
    case P::Altitude:
      Angle = Altitude * .36;
      break;
    case P::Brightness:
      Angle = Levels[2 + P::Screen(Part)] * 260. - 130.;
      break;
    default:
      Distance = Pressed ? .18 : 0.;
    }
  }
  if (Angle != 0)
    Rotation = FQuat(FVector(.975, 0., -.224).GetSafeNormal(), FMath::DegreesToRadians(-Angle));
  return FTransform(Rotation, FVector(Distance, 0, 0));
}

namespace
{
bool Dial(int Part)
{
  return (Part >= P::Throttle && Part <= P::Trim) || (Part >= P::Dimmers && Part < P::Breakers) ||
         (Part >= P::Left && Part < P::Nav && P::KeyIndex(Part) < P::SpeedSource);
}
void ResetReferences(FTrainerPanelState &S)
{
  const FTrainerPanelState Default;
  S.Heading = Default.Heading;
  S.Speed = Default.Speed;
  S.Altitude = Default.Altitude;
  S.Options = 0;
}
} // namespace
void FTrainerPanel::Adjust(int Part, double Steps, FlightInput &C)
{
  auto Level = [&](float &V, float Min = 0.f) { V = FMath::Clamp(float(V + .05 * Steps), Min, 1.f); };
  if (Part == P::Throttle)
  {
    C.throttle = FMath::Clamp(C.throttle + .025 * Steps, 0., 1.);
    OwnsThrottle = true;
  }
  else if (Part == P::Mixture)
    State.Mixture = FMath::Clamp(float(State.Mixture + .025 * Steps), 0.f, 1.f);
  else if (Part == P::Trim)
    C.trim = FMath::Clamp(C.trim + .025 * Steps, -1., 1.);
  else if (Part >= P::Dimmers && Part < P::Breakers)
  {
    const int I = Part - P::Dimmers;
    Level(State.Levels[I], I == 2 || I == 3 ? .1f : 0.f);
  }
  else if (Part >= P::Left && Part < P::Nav && PoweredState().Powered(2 + P::Screen(Part)))
  {
    const int Delta = FMath::RoundToInt(Steps);
    switch (P::KeyIndex(Part))
    {
    case P::Heading:
      State.Heading = ((State.Heading + Delta) % 360 + 360) % 360;
      break;
    case P::Speed:
      State.Speed = FMath::Clamp(State.Speed + Delta, 0, 250);
      break;
    case P::Altitude:
      State.Altitude = FMath::Clamp(State.Altitude + 10 * Delta, -500, 10000);
      break;
    case P::Brightness:
      Level(State.Levels[2 + P::Screen(Part)], .1f);
      return;
    default:
      return;
    }
    State.Options |= 1u << P::Bugs;
  }
}
void FTrainerPanel::Click(int Part, FlightInput &C, const FlightState &Flight)
{
  if (Part >= P::Nav)
    State.Toggle(Part);
  else if (Part >= P::Left)
  {
    const int Screen = P::Screen(Part), K = P::KeyIndex(Part);
    if (!PoweredState().Powered(2 + Screen))
      return;
    if (K >= P::PageKey)
    {
      State.Page[Screen] = K - P::PageKey;
      return;
    }
    switch (K)
    {
    case P::Heading:
    case P::SyncHeading:
      State.Heading = (FMath::RoundToInt(Flight.heading) + 360) % 360;
      break;
    case P::Speed:
    case P::SyncSpeed:
      State.Speed = FMath::Clamp(FMath::RoundToInt(State.Velocity(Flight) * 1.94384), 0, 250);
      break;
    case P::Altitude:
    case P::SyncAltitude:
      State.Altitude = FMath::Clamp(FMath::RoundToInt(State.Height(Flight)), -500, 10000);
      break;
    case P::Reset:
      ResetReferences(State);
      return;
    case P::Brightness:
      State.Levels[2 + Screen] = 1.f;
      return;
    default:
      State.Options ^= 1u << K;
      return;
    }
    State.Options |= 1u << P::Bugs;
  }
  else if (Part >= P::Breakers)
    State.Switches ^= 1u << (12 + Part - P::Breakers);
  else if (Part >= P::Dimmers)
    State.Levels[Part - P::Dimmers] = 1.f;
  else if (Part == P::Ignition)
    C.ignition = 1 - C.ignition;
  else if (Part == P::FlapsUp || Part == P::FlapsDown)
    State.MoveFlaps(C, Part == P::FlapsUp ? -1 : 1);
  else if (Part >= P::Master)
    State.Toggle(Part);
  else if (Part == P::Trim)
    C.trim = 0;
}

FString FTrainerPanel::Hint(int Part, const FlightInput &C) const
{
  if (Part == INDEX_NONE)
    return TEXT("Select a switch or dial");
  auto Percent = [](const TCHAR *Name, double V) {
    return FString::Printf(TEXT("%s   %.1f%%"), Name, V * 100);
  };
  auto Status = [](const TCHAR *Name, bool Enabled) {
    return FString::Printf(TEXT("%s   %s"), Name, Enabled ? TEXT("ON") : TEXT("OFF"));
  };
  if (Part >= P::Nav)
  {
    const TCHAR *Name = Part == P::Nav ? TEXT("Position lights") : TEXT("Landing light");
    if (State.IsOn(Part) && !State.IsOn(P::Master))
      return FString(Name) + TEXT("   ON   /   BAT OFF");
    return Status(Name, State.IsOn(Part));
  }
  if (Part >= P::Left)
  {
    const int Screen = P::Screen(Part), K = P::KeyIndex(Part);
    if (!PoweredState().Powered(2 + Screen))
      return TEXT("Display off   /   Check master, power and breaker");
    switch (K)
    {
    case P::Heading:
      return FString::Printf(TEXT("Heading reference   %03d deg"), State.Heading);
    case P::Speed:
      return FString::Printf(TEXT("Speed reference   %d kt"), State.Speed);
    case P::Altitude:
      return FString::Printf(TEXT("Altitude reference   %d m"), State.Altitude);
    case P::Brightness:
      return Percent(TEXT("Brightness"), State.Levels[2 + Screen]);
    case P::SpeedSource:
      return State.Option(K) ? TEXT("Ground speed   /   select IAS")
                             : TEXT("Indicated airspeed   /   select GS");
    case P::SpeedUnits:
      return State.Option(K) ? TEXT("km/h   /   select knots") : TEXT("Knots   /   select km/h");
    case P::HeightUnits:
      return State.Option(K) ? TEXT("Feet   /   select metres") : TEXT("Metres   /   select feet");
    case P::HeightSource:
      return State.Option(K) ? TEXT("Altitude MSL   /   select AGL") : TEXT("Height AGL   /   select MSL");
    case P::ClimbUnits:
      return State.Option(K) ? TEXT("ft/min   /   select m/s") : TEXT("m/s   /   select ft/min");
    case P::SyncHeading:
      return TEXT("Set reference to current heading");
    case P::SyncSpeed:
      return TEXT("Set reference to current speed");
    case P::SyncAltitude:
      return TEXT("Set reference to current altitude");
    case P::Bugs:
      return Status(TEXT("Reference markers"), State.Option(K));
    case P::Reset:
      return TEXT("Reset references and units");
    default: {
      static const TCHAR *Names[] = {TEXT("Primary flight display"), TEXT("Engine"),
                                     TEXT("Flight controls"),        TEXT("Weather"),
                                     TEXT("Local position"),         TEXT("Reference markers")};
      return Names[K - P::PageKey];
    }
    }
  }
  if (Part >= P::Power)
  {
    const int Channel = (Part - P::Power) % 6;
    static const TCHAR *Names[] = {TEXT("Panel light"),   TEXT("Cabin light"), TEXT("Left display"),
                                   TEXT("Right display"), TEXT("Map light"),   TEXT("Flood light")};
    const TCHAR *Name = Names[Channel];
    if (Part >= P::Breakers)
      return FString::Printf(TEXT("%s   /   breaker %s"), Name,
                             (State.Switches & (1u << (12 + Channel))) ? TEXT("OUT") : TEXT("IN"));
    if (Part >= P::Dimmers)
      return Percent(Name, State.Levels[Channel]);
    return Status(Name, State.IsOn(Part));
  }
  switch (Part)
  {
  case P::Throttle:
    return Percent(TEXT("Throttle"), C.throttle);
  case P::Mixture:
    return Percent(TEXT("Mixture"), State.Mixture);
  case P::Trim:
    return FString::Printf(TEXT("Elevator trim   %+.1f%%"), C.trim * 100);
  case P::Master:
    return Status(TEXT("Battery master"), State.IsOn(Part));
  case P::Ignition:
    return Status(ManualStart ? TEXT("Ignition / J starter") : TEXT("Ignition / auto start"),
                  C.ignition > .5);
  case P::Fuel:
    return Status(TEXT("Fuel supply"), State.IsOn(Part));
  case P::Park:
    return Status(TEXT("Parking brake"), State.IsOn(Part));
  default:
    return !State.IsOn(P::Master)
               ? TEXT("Flaps   /   no electrical power")
               : Percent(Part == P::FlapsUp ? TEXT("Retract flaps") : TEXT("Extend flaps"), C.flaps);
  }
}

void FTrainerPanel::SetActive(AFlyingCoreSimAircraftActor &Aircraft, APlayerController &PC, bool Enable)
{
  Active = Enable;
  Held = INDEX_NONE;
  int32 W = 0, H = 0;
  PC.GetViewportSize(W, H);
  Cursor = FVector2D(W * .5, H * .5);
  Aircraft.SetCockpitCameraMode(Enable ? EFlyingCockpitCameraMode::Instruments
                                       : EFlyingCockpitCameraMode::Pilot);
  if (auto *HUD = Cast<AFlyingFlightHUD>(PC.GetHUD()))
    HUD->PanelActive = Enable;
}

int32 FTrainerPanel::Pick(const FVector2D &Point) const
{
  int Best = INDEX_NONE;
  double Score = 2.1;
  for (int I = P::Throttle; I < P::Count; ++I)
  {
    const FVector2D D = (Point - Centers[I]) / Radii[I];
    if (FMath::Abs(D.X) <= 1 && FMath::Abs(D.Y) <= 1 && D.SizeSquared() < Score)
    {
      Best = I;
      Score = D.SizeSquared();
    }
  }
  return Best;
}

void FTrainerPanel::Update(AFlyingCoreSimAircraftActor &Aircraft, APlayerController &PC,
                           FlightInput &Controls, const FlightState &Flight)
{
  int32 W = 0, H = 0;
  PC.GetViewportSize(W, H);
  if (W <= 0 || H <= 0)
    return;
  // Work entirely in airframe space. A world-space trace using last frame's
  // camera would miss a small moving switch and require collision bodies.
  auto *Camera = Aircraft.GetActiveCameraComponent();
  constexpr double Distance = 64.;
  const double Scale = FMath::Min(W / 93., H / 50.);
  Camera->SetFieldOfView(FMath::RadiansToDegrees(2. * FMath::Atan(W / (2. * Scale * Distance))));
  const FTransform Local = Camera->GetComponentTransform().GetRelativeTransform(Aircraft.GetActorTransform());
  for (int I = P::Throttle; I < P::Count; ++I)
  {
    const FVector V = Local.InverseTransformPosition(Aircraft.TrainerControlCenter(I));
    const double Factor = Scale * Distance / FMath::Max(1., V.X);
    Centers[I] = FVector2D(W * .5 + V.Y * Factor, H * .5 - V.Z * Factor);
    FVector2D Radius(1.13, 1.13);
    if (I <= P::Trim)
      Radius = FVector2D(2.26, 2.4);
    else if (I < P::Dimmers)
      Radius = FVector2D(.94, 1.42);
    else if (I < P::Breakers)
      Radius = FVector2D(1.43, 1.65);
    else if (I >= P::Nav)
      Radius = FVector2D(1.38, 1.42);
    else if (I >= P::Left)
    {
      const int K = P::KeyIndex(I);
      if (K >= P::PageKey)
        Radius = FVector2D(2.04, .89);
      else if (K >= P::SpeedSource)
        Radius = FVector2D(1.05, 1.06);
      else
        Radius = FVector2D(1.36, 1.36);
    }
    Radii[I] = Radius * Factor;
  }
  // Use device deltas rather than camera sensitivity or look smoothing. A
  // residual look delta can otherwise move a click to a neighbouring switch.
  if (!PC.PlayerInput)
    return;
  const FVector2D Delta(PC.PlayerInput->GetRawKeyValue(EKeys::MouseX),
                        -PC.PlayerInput->GetRawKeyValue(EKeys::MouseY));
  if (Held == INDEX_NONE || !Dial(Held))
    Cursor += Delta;
  Cursor.X = FMath::Clamp(Cursor.X, 0., double(W - 1));
  Cursor.Y = FMath::Clamp(Cursor.Y, 0., double(H - 1));
  int Hover = Pick(Cursor);
  if (Held == INDEX_NONE && Hover != INDEX_NONE && PC.WasInputKeyJustPressed(EKeys::LeftMouseButton))
  {
    Held = Hover;
    Moved = false;
    Accumulated = 0;
    if (!Dial(Held))
      Click(Held, Controls, Flight);
    UE_LOG(LogTemp, Verbose, TEXT("Trainer panel press %d"), Held);
  }
  if (Held != INDEX_NONE && Dial(Held))
  {
    Accumulated += (Delta.X - Delta.Y) / FMath::Max(3., H / 170.);
    const int Ticks = FMath::TruncToInt(Accumulated);
    if (Ticks)
    {
      Accumulated -= Ticks;
      Moved = true;
      Adjust(Held, Ticks, Controls);
    }
  }
  if (Held != INDEX_NONE &&
      (!PC.IsInputKeyDown(EKeys::LeftMouseButton) || PC.WasInputKeyJustReleased(EKeys::LeftMouseButton)))
  {
    if (Dial(Held) && !Moved)
      Click(Held, Controls, Flight);
    Held = INDEX_NONE;
  }
  if (Held != INDEX_NONE)
    Hover = Held;
  int Wheel = int(PC.WasInputKeyJustPressed(EKeys::MouseScrollUp)) -
              int(PC.WasInputKeyJustPressed(EKeys::MouseScrollDown));
  if (Wheel && Dial(Hover))
  {
    Adjust(Hover, Wheel, Controls);
    Moved = true;
  }
  if (auto *HUD = Cast<AFlyingFlightHUD>(PC.GetHUD()))
  {
    for (int I = 0; I < 12; ++I)
    {
      const int Part = P::Master + I;
      const bool Position = Part == P::Ignition    ? Controls.ignition > .5
                            : Part == P::FlapsUp   ? Controls.flaps < .2
                            : Part == P::FlapsDown ? Controls.flaps > .9
                                                   : State.IsOn(Part);
      HUD->SwitchLamps[I] = Centers[Part] + FVector2D(0, 1.66 * Scale);
      HUD->SwitchStatus[I] = Position ? (I >= 6 && !PoweredState().Powered(I - 6) ? 2 : 1) : 0;
    }
    for (int I = 0; I < 2; ++I)
    {
      const int Part = P::Nav + I;
      HUD->SwitchLamps[12 + I] = Centers[Part] + FVector2D(0, 1.66 * Scale);
      HUD->SwitchStatus[12 + I] = PoweredState().ExteriorPower(Part) ? 1 : State.IsOn(Part) ? 2 : 0;
    }
    // The head-on instrument camera is perpendicular to both displays.
    // Use their mesh corners, not a second hand-authored screen layout.
    TArray<FVector> Corners;
    HUD->PanelTexture = Aircraft.TrainerScreenCorners(Corners);
    for (auto &Screen : HUD->Screens)
      Screen.Init();
    for (int I = 0; I < Corners.Num(); ++I)
    {
      const FVector V = Local.InverseTransformPosition(Corners[I]);
      const double Factor = Scale * Distance / FMath::Max(1., V.X);
      HUD->Screens[I / 4] += FVector2D(W * .5 + V.Y * Factor, H * .5 - V.Z * Factor);
    }
    HUD->PanelCursor = Cursor;
    HUD->PanelHint = Hint(Hover, Controls);
    HUD->PanelAction = Dial(Hover)           ? TEXT("DRAG   /   WHEEL")
                       : Hover != INDEX_NONE ? TEXT("LEFT CLICK")
                                             : TEXT("MOVE MOUSE");
    HUD->PanelHeld = Held != INDEX_NONE;
    HUD->PanelRadius = Hover == INDEX_NONE ? FVector2D::ZeroVector : Radii[Hover];
    HUD->PanelTarget = Hover == INDEX_NONE ? Cursor : Centers[Hover];
  }
}

// Offscreen acceptance drives the same relative mouse axes and buttons as the
// live player. Do not assign Cursor, Held, the selected page or flight inputs.
void FTrainerPanel::Exercise(APlayerController &PC, int Frame)
{
  const auto Device = FInputDeviceId::CreateFromInternalId(0);
  auto Button = [&](FKey K, bool Down) {
    PC.InputKey(
        FInputKeyEventArgs(nullptr, Device, K, Down ? IE_Pressed : IE_Released, FPlatformTime::Cycles64()));
  };
  auto Axis = [&](FKey K, double Delta) {
    PC.InputKey(FInputKeyEventArgs(nullptr, Device, K, float(Delta), .05f, 1, FPlatformTime::Cycles64()));
  };
  if (Frame == 0 || Frame == 1 || Frame == 650 || Frame == 651 || Frame == 720 || Frame == 721 ||
      Frame == 754 || Frame == 755)
    Button(EKeys::RightMouseButton, Frame % 2 == 0);
  if (!Active)
    return;
  if (Frame == 4)
  {
    int Reachable = 0;
    int32 W = 0, H = 0;
    PC.GetViewportSize(W, H);
    for (int I = P::Throttle; I < P::Count; ++I)
    {
      const FVector2D V = Centers[I];
      if (Pick(V) == I && V.X > 0 && V.X < W && V.Y > 0 && V.Y < H * .94)
        ++Reachable;
    }
    UE_LOG(LogTemp, Display, TEXT("LKCTRE panel reachable %d"), Reachable);
  }
  // Visit every accessory and bezel using real mouse presses. Toggle each
  // circuit twice, so both displays have power when exercising their menus.
  if (Frame >= 320 && Frame < 600)
  {
    const int N = (Frame - 320) / 4;
    const int Target = N < 12   ? P::Power + N / 2
                       : N < 24 ? P::Breakers + (N - 12) / 2
                       : N < 30 ? P::Dimmers + N - 24
                                : P::Left + N - 30;
    switch (Frame % 4)
    {
    case 0: {
      const FVector2D D = Centers[Target] - Cursor;
      Axis(EKeys::MouseX, D.X);
      Axis(EKeys::MouseY, -D.Y);
      break;
    }
    case 1:
      Button(EKeys::LeftMouseButton, true);
      break;
    case 2:
      UE_LOG(LogTemp, Display, TEXT("LKCTRE mouse target %d picked %d"), Target, Held);
      Button(EKeys::LeftMouseButton, false);
      break;
    }
    return;
  }
  struct FAction
  {
    int At, Part;
    double Drag = 0;
    bool Wheel = false;
  };
  static const FAction Actions[] = {{6, P::Park},
                                    {15, P::Master},
                                    {24, P::Ignition},
                                    {33, P::FlapsDown},
                                    {42, P::Master},
                                    {51, P::Throttle, .17},
                                    {60, P::FlapsDown},
                                    {69, P::Trim, 0, true},
                                    {78, P::Left + P::Heading, 0, true},
                                    {87, P::Right + P::PageKey + P::ControlsPage},
                                    {96, P::Left + P::SpeedUnits},
                                    {105, P::Dimmers + 2, -.05},
                                    {114, P::Left + P::Bugs},
                                    {123, P::Left + P::SyncHeading},
                                    {132, P::Mixture, -.034},
                                    {141, P::FlapsUp},
                                    {150, P::Throttle, 0, true},
                                    {168, P::Right + P::PageKey + P::EnginePage},
                                    {178, P::Mixture, -.33},
                                    {188, P::Fuel},
                                    {198, P::Power + 1},
                                    {208, P::Power + 4},
                                    {218, P::Breakers + 2},
                                    {248, P::Breakers + 2},
                                    {258, P::Ignition},
                                    {268, P::Throttle, -.32},
                                    {278, P::Fuel},
                                    {288, P::Mixture, .32},
                                    {298, P::Nav},
                                    {308, P::Landing},
                                    {608, P::Master},
                                    {617, P::Master},
                                    {730, P::Landing},
                                    {740, P::Nav}};
  for (auto A : Actions)
  {
    const int Phase = Frame - A.At;
    if (Phase < 0 || Phase > 7)
      continue;
    if (Phase == 0)
    {
      const FVector2D D = Centers[A.Part] - Cursor;
      Axis(EKeys::MouseX, D.X);
      Axis(EKeys::MouseY, -D.Y);
    }
    else if (Phase == 3)
    {
      if (A.Wheel)
        UE_LOG(LogTemp, Display, TEXT("LKCTRE mouse target %d picked %d"), A.Part, Pick(Cursor));
      Button(A.Wheel ? EKeys::MouseScrollUp : EKeys::LeftMouseButton, true);
    }
    else if (Phase == 4 && !A.Wheel)
    {
      UE_LOG(LogTemp, Display, TEXT("LKCTRE mouse target %d picked %d"), A.Part, Held);
      if (A.Drag == 0)
        continue;
      int32 W, H;
      PC.GetViewportSize(W, H);
      Axis(EKeys::MouseY, H * A.Drag);
    }
    else if (Phase == 6)
      Button(A.Wheel ? EKeys::MouseScrollUp : EKeys::LeftMouseButton, false);
  }
}
