#include "RegionalFlight.h"
#include "FlightDataPaths.h"
#include "CesiumGeoreference.h"
#include "Camera/CameraActor.h"
#include "Components/AudioComponent.h"
#include "Camera/CameraComponent.h"
#include "Engine/Engine.h"
#include "Engine/StaticMesh.h"
#include "EngineUtils.h"
#include "FlightLandscape.h"
#include "FlightAudioSynth.h"
#include "FlyingCoreSimAircraftActor.h"
#include "FlyingFlightHUD.h"
#include "FlyingRegionalWorld.h"
#include "GameFramework/PlayerController.h"
#include "InputKeyEventArgs.h"
#include "Misc/FileHelper.h"
#include "UnrealClient.h"
#include "flying/core_sim/selected_package.hpp"

namespace
{
FString Folder()
{
  return FPaths::ConvertRelativePathToFull(FPaths::ProjectSavedDir() / TEXT("LKCTREFlight"));
}
FString Identity()
{
  return UTF8_TO_TCHAR(flying::core_sim::selected_package_runtime().current().manifest_sha256.c_str());
}
void WriteLine(FArchive &Stream, const FString &Line)
{
  FTCHARToUTF8 Bytes(*Line);
  Stream.Serialize(const_cast<ANSICHAR *>(Bytes.Get()), Bytes.Length());
}
FVector VectorOf(const double *V)
{
  return FVector(V[0], V[1], V[2]);
}
} // namespace

bool FRegionalFlight::Requested()
{
#if WITH_EDITOR
  return FParse::Param(FCommandLine::Get(), TEXT("LKCTREFlight"));
#else
  return false;
#endif
}

bool FRegionalFlight::BindSurroundings(AFlyingRegionalWorld &Region)
{
  Region.FlightLandscape = MakeShared<FFlightLandscape>();
  if (!Region.FlightLandscape->Load(Region, bFromMenu ? SceneFolder : Folder(), bFromMenu ? SceneIdentity : Identity()))
  {
    UE_LOG(LogTemp, Error, TEXT("Cannot load matching 10 km flight landscape and surface"));
    Region.FlightLandscape.Reset();
    return false;
  }
  return true;
}

FRegionalFlight::~FRegionalFlight()
{
  if (bFromMenu && Telemetry) Telemetry->Flush();
  if (Model)
    Close(Model);
  if (Library)
    FPlatformProcess::FreeDllHandle(Library);
}

void FRegionalFlight::Start(AActor &Owner)
{
  FString Root = FPaths::ConvertRelativePathToFull(FPaths::ProjectDir() / TEXT(".."));
  FPaths::CollapseRelativeDirectories(Root);
  const FString Lib = Root / TEXT(".forgemind-tmp/jsb/flight/Release/FlyingFlight.dll");
  Library = FPlatformProcess::GetDllHandle(*Lib);
  bCheck = FParse::Param(FCommandLine::Get(), TEXT("CircuitCheck"));
  bInputCheck = FParse::Param(FCommandLine::Get(), TEXT("FlightInputCheck"));
  for (TActorIterator<AFlyingRegionalWorld> It(Owner.GetWorld()); It; ++It)
  {
    Scene = *It;
    break;
  }
  if (!Library || !Scene.IsValid() || !WeatherView.Initialize(*Scene))
  {
    Finish(false);
    return;
  }
  auto Open =
      reinterpret_cast<decltype(&OpenFlight)>(FPlatformProcess::GetDllExport(Library, TEXT("OpenFlight")));
  Step = reinterpret_cast<decltype(Step)>(FPlatformProcess::GetDllExport(Library, TEXT("StepTrainer")));
  Close = reinterpret_cast<decltype(Close)>(FPlatformProcess::GetDllExport(Library, TEXT("CloseFlight")));
  Stick = reinterpret_cast<decltype(Stick)>(FPlatformProcess::GetDllExport(Library, TEXT("ReadStick")));
  Power = reinterpret_cast<decltype(Power)>(FPlatformProcess::GetDllExport(Library, TEXT("FlightPowerHP")));
  if (!Open || !Step || !Close || !Stick || !Power)
  {
    Finish(false);
    return;
  }
  const FString Sha = bFromMenu ? SceneIdentity : Identity();
  char Error[512]{};
  Model = Open(TCHAR_TO_UTF8(*(Root / TEXT("core_sim/jsbsim"))),
               TCHAR_TO_UTF8(*((bFromMenu ? SceneFolder : Folder()) / TEXT("surface.bin"))), TCHAR_TO_UTF8(*Sha), Error);
  if (!Model)
  {
    UE_LOG(LogTemp, Error, TEXT("Flight model error %s"), UTF8_TO_TCHAR(Error));
    Finish(false);
    return;
  }
  if (bFromMenu)
  {
    auto* Geo = ACesiumGeoreference::GetDefaultGeoreference(&Owner);
    auto SetRoute = reinterpret_cast<decltype(&SetFlightRoute)>(FPlatformProcess::GetDllExport(Library,TEXT("SetFlightRoute")));
    if (!Geo || !SetRoute || !CatalogHeight || !Scene->FlightLandscape)
    {
      Finish(false);
      return;
    }
    Boundary = Scene->FlightLandscape->Boundary;
    Route.context = this;
    Route.height = [](void* Context,double X,double Y,double* Z)
    {
      return static_cast<FRegionalFlight*>(Context)->CatalogHeight(X,Y,*Z);
    };
    if (!Destination.IsEmpty())
    {
      const auto Target = Geo->TransformLongitudeLatitudeHeightPositionToUnreal(FVector(TargetLonLat.X,TargetLonLat.Y,450.));
      Route.east = Target.X * .01;
      Route.south = Target.Y * .01;
      Command.waypoint = 5;
      bMovingMap = true;
    }
    if (!SetRoute(Model,&Route))
    {
      Finish(false);
      return;
    }
    if (Route.airborne)
    {
      Controls = FlightInput{.69,0,0,0,0,0,0,0,1};
      Panel.State.Toggle(TrainerPanel::Park);
      Command.heading = (FMath::RoundToInt(Route.heading)+360)%360;
      Command.altitude = FMath::Clamp(FMath::RoundToInt(Route.altitude),400,4000);
      Command.ap = Destination.IsEmpty() ? 1 : 2;
    }
    UE_LOG(LogTemp, Display, TEXT("Location trainer %s -> %s  airborne=%d cold=%d  target %.1f %.1f"), *Departure,*Destination,Route.airborne,bColdStart,Route.east,Route.south);
  }
  FParse::Value(FCommandLine::Get(), TEXT("Stick="), Joystick);
  FParse::Value(FCommandLine::Get(), TEXT("Pedals="), Pedals);
  bReplay = bCheck || FParse::Param(FCommandLine::Get(), TEXT("FlightReplay"));
  if (!bCheck && !bInputCheck)
  {
    if (bFromMenu ? bColdStart : FParse::Param(FCommandLine::Get(), TEXT("ColdDark")))
      SetCold();
    double StartHour = 12.;
    FParse::Value(FCommandLine::Get(), TEXT("StartHour="), StartHour);
    if (FMath::IsFinite(StartHour) && StartHour >= 0. && StartHour < 24.)
      Clock.Ticks = FMath::RoundToInt(StartHour * Clock.Hour) % Clock.Day;
    int32 DayRate = 1;
    FParse::Value(FCommandLine::Get(), TEXT("DayRate="), DayRate);
    for (uint8 I = 0; I < UE_ARRAY_COUNT(Clock.Rates); ++I)
      if (Clock.Rates[I] == DayRate)
        Clock.Mode = I;
  }
  if (bCheck)
    Panel.State.Toggle(TrainerPanel::Nav);
  if (bReplay)
  {
    if (!FFileHelper::LoadFileToArray(Commands, *(Folder() / (bCheck        ? TEXT("circuit.bin")
                                                              : bInputCheck ? TEXT("input.bin")
                                                                            : TEXT("last.bin")))) ||
        Commands.Num() <= 64 || FMemory::Memcmp(Commands.GetData(), TCHAR_TO_UTF8(*Sha), 64))
    {
      Finish(false);
      return;
    }
    // Original circuit files and pre-weather pilot recordings contain only FlightInput.
    bSystemsRecording = Commands.Num() >= 72 && !FMemory::Memcmp(Commands.GetData() + 64, "LKFLT003", 8);
    if (bSystemsRecording)
      Stride += sizeof(Command);
    bClimateRecording = bSystemsRecording ||
                        (Commands.Num() >= 72 && !FMemory::Memcmp(Commands.GetData() + 64, "LKSKY002", 8));
    if (bClimateRecording)
      Stride += sizeof(Climate);
    bClockRecording =
        bClimateRecording || Commands.Num() >= 72 && !FMemory::Memcmp(Commands.GetData() + 64, "LKDAY001", 8);
    if (bClockRecording)
      Stride += sizeof(Clock.Ticks) + sizeof(Clock.Mode);
    bPanelRecording =
        bClockRecording || (Commands.Num() >= 72 && !FMemory::Memcmp(Commands.GetData() + 64, "LKPANEL1", 8));
    if (bPanelRecording)
      Stride += sizeof(FTrainerPanelState);
    if (bPanelRecording || (Commands.Num() >= 72 && !FMemory::Memcmp(Commands.GetData() + 64, "LKWEATH1", 8)))
    {
      Header += 8;
      Stride += sizeof(FlightSky);
    }
    if (Commands.Num() <= Header || (Commands.Num() - Header) % Stride)
    {
      Finish(false);
      return;
    }
  }
  else if (!bFromMenu)
  {
    Recorder.Reset(IFileManager::Get().CreateFileWriter(
        *(Folder() / (bInputCheck ? TEXT("input.bin") : TEXT("last.bin")))));
    if (!Recorder)
    {
      Finish(false);
      return;
    }
    WriteLine(*Recorder, Sha + TEXT("LKFLT003"));
  }
  Telemetry.Reset(IFileManager::Get().CreateFileWriter(
      *((bFromMenu ? FlyingData::UserRoot() : Folder()) /
        (bFromMenu ? TEXT("location.csv") : bCheck        ? TEXT("check.csv")
                    : bInputCheck ? (bReplay ? TEXT("input-replay.csv") : TEXT("input.csv"))
                    : bReplay     ? TEXT("replay.csv")
                                  : TEXT("last.csv")))));
  if (!Telemetry)
  {
    Finish(false);
    return;
  }
  WriteLine(*Telemetry,
            TEXT("step,east,south,up,roll,pitch,heading,ias,vertical,rpm,wow,runway,agl,"
                 "groundSpeed,running,sky,windNorth,windEast,visibility,rain,friction,throttle,mixture,flaps,"
                 "trim,ignition,brake,master,fuel,switches,options,pfd,mfd,pfdLevel,mfdLevel,hdgRef,"
                 "localSeconds,dayRate,navLight,landingLight,season,customWeather,autoWeather,effectQuality,"
                 "cloudBase,cover,leftL,rightL,lph,kg,cgIn,latIn,ah,busV,amps,loadA,altA,chtC,oilC,oilPsi,"
                 "derate,aoa,spin,induced,thermal,wake,crosswind,impact,bounces,ap,gps,radio,comKhz,failures,"
                 "flapActual,starter,magnetos,selector,manual\n"));
  if (!FParse::Param(FCommandLine::Get(), TEXT("NoSound")))
  {
    Sound = NewObject<UFlightAudioSynth>(&Owner);
    Sound->Configure((bCheck || (bInputCheck && !bReplay)) &&
                     FParse::Param(FCommandLine::Get(), TEXT("FlightSoundCheck")));
    Sound->SetupAttachment(Owner.GetRootComponent());
    Sound->RegisterComponent();
    Sound->Start();
  }
  UE_LOG(LogTemp, Display, TEXT("LKCTRE flight ready %s"), *Owner.GetName());
}
void FRegionalFlight::Finish(bool bSuccess)
{
  bFinished = true;
  if (Receiver.IsValid())
    Receiver->Stop();
  if (Sound.IsValid())
  {
    if (bSuccess &&
        !Sound->FinishCapture(Folder() / (bCheck ? TEXT("circuit-audio.f32") : TEXT("flight-audio.f32"))))
      UE_LOG(LogTemp, Error, TEXT("LKCTRE audio capture failed"));
    Sound->Stop();
  }
  Telemetry.Reset();
  Recorder.Reset();
  if (!bSuccess)
    UE_LOG(LogTemp, Error, TEXT("LKCTRE flight failed, check surface and model"));
  if (bSuccess && bCheck)
    UE_LOG(LogTemp, Display, TEXT("LKCTRE visual maximum error %.8f cm"), PeakErrorCm);
  if (bCheck || bInputCheck)
  {
    UE_LOG(LogTemp, Display, TEXT("LKCTRE circuit finished %d steps"), Steps);
    FPlatformMisc::RequestExit(false);
  }
}

void FRegionalFlight::ReadInput(APlayerController &PC, double Delta)
{
  const auto Down = [&](FKey Key) { return PC.IsInputKeyDown(Key) ? 1. : 0.; };
  auto Axis = [&](FKey Key) { return double(PC.GetInputAnalogKeyState(Key)); };
  if (PC.WasInputKeyJustPressed(EKeys::T))
    Clock.Shift(PC.IsInputKeyDown(EKeys::LeftShift) || PC.IsInputKeyDown(EKeys::RightShift) ? -1 : 1);
  if (PC.WasInputKeyJustPressed(EKeys::N))
    Clock.SwapDayNight();
  if (PC.WasInputKeyJustPressed(EKeys::V) || PC.WasInputKeyJustPressed(EKeys::Y))
    Clock.NextRate();
  DeckInput(PC);
  if (SystemPage < 0)
    Conditions(PC);
  if (PC.WasInputKeyJustPressed(EKeys::I))
    Controls.ignition = 1 - Controls.ignition;
  if (Controls.ignition && Command.magnetos == 0)
    Command.magnetos = 3;
  if (Panel.State.IsOn(TrainerPanel::Fuel) && Command.selector == 3)
    Command.selector = 2;
  if (PC.WasInputKeyJustPressed(EKeys::B))
    Panel.State.Toggle(TrainerPanel::Park);
  if (PC.WasInputKeyJustPressed(EKeys::F))
    Panel.State.MoveFlaps(Controls, 0);
  Controls.throttle =
      FMath::Clamp(Controls.throttle + Delta * .5 * (Down(EKeys::W) - Down(EKeys::S)), 0., 1.);
  Controls.trim =
      FMath::Clamp(Controls.trim + Delta * .25 * (Down(EKeys::PageUp) - Down(EKeys::PageDown)), -1., 1.);
  double Pitch = (WeatherRow < 0 && SystemPage < 0 ? Down(EKeys::Up) - Down(EKeys::Down) : 0.) +
                 Axis(EKeys::Gamepad_LeftY);
  double Roll = (WeatherRow < 0 && SystemPage < 0 ? Down(EKeys::Right) - Down(EKeys::Left) : 0.) +
                Axis(EKeys::Gamepad_LeftX);
  double Yaw = Down(EKeys::A) - Down(EKeys::D) - Axis(EKeys::Gamepad_RightX);
  double Brake = FMath::Max(Down(EKeys::SpaceBar), Axis(EKeys::Gamepad_LeftTriggerAxis));
  double Axes[6]{};
  const auto Dead = [](double V) { return FMath::Abs(V) < .05 ? 0. : V; };
  if (Joystick >= 0 && Stick(Joystick, Axes))
  {
    Roll += Dead(Axes[0]);
    Pitch -= Dead(Axes[1]);
    const double Lever = (1 - Axes[2]) * .5;
    if (FMath::Abs(Lever - LastLever) > .025 && Panel.Held != TrainerPanel::Throttle)
    {
      Panel.OwnsThrottle = false;
      LastLever = Lever;
    }
    if (!Panel.OwnsThrottle)
      Controls.throttle = Lever;
    Yaw -= Dead(Axes[3]);
  }
  Controls.brakeLeft = Controls.brakeRight = Brake;
  if (Pedals >= 0 && Stick(Pedals, Axes))
  {
    Yaw = -Dead(Axes[2]);
    Controls.brakeLeft = FMath::Max(Brake, (1 + Axes[0]) * .5);
    Controls.brakeRight = FMath::Max(Brake, (1 + Axes[1]) * .5);
  }
  if (Panel.State.IsOn(TrainerPanel::Park))
    Controls.brakeLeft = Controls.brakeRight = 1;
  Controls.elevator = FMath::FInterpConstantTo(Controls.elevator, FMath::Clamp(Pitch, -1., 1.), Delta, 1.8);
  Controls.aileron = FMath::FInterpConstantTo(Controls.aileron, FMath::Clamp(Roll, -1., 1.), Delta, 2.);
  Controls.rudder = FMath::FInterpConstantTo(Controls.rudder, FMath::Clamp(Yaw, -1., 1.), Delta, 2.);
}

// After landing, inspect the four outer tiles and the town using the same
// resident scene and distance-dependent vegetation as the live flight.
bool FRegionalFlight::InspectLandscape(APlayerController &PC)
{
  struct FView
  {
    FVector Eye;
    double Hour;
    const TCHAR *Name;
    int Season = 1;
    double Pitch = -22.;
  };
  // Return to the same street at three hours to observe individual windows
  // independently of the all-night street lights. Keep the physics trace unchanged.
  const FVector Village(-1428, -702, 13);
  const FView Views[] = {{{-4415, -3537, 155}, 12, TEXT("region-0")},
                         {{3538, -4413, 170}, 12, TEXT("region-1")},
                         {{-3539, 4416, 240}, 12, TEXT("region-2")},
                         {{4414, 3540, 255}, 12, TEXT("region-3")},
                         {{-2208, -1768, 55}, 12, TEXT("region-4")},
                         {Village, 21.5, TEXT("village-evening")},
                         {Village, 23., TEXT("village-late")},
                         {Village, 2., TEXT("village-night")},
                         {{-218, -335, 19}, 23., TEXT("strip-approach"), 1, -5.},
                         {{-230, -360, 335}, 2.08333, TEXT("village-overflight"), 1, -15.},
                         // Match the seasons at noon, outside the warm winter sunset.
                         {Village, 12., TEXT("country-summer")},
                         {Village, 12., TEXT("country-autumn"), 2},
                         {Village, 12., TEXT("country-winter"), 3},
                         {{-2208, -1768, 55}, 15., TEXT("country-woods"), 2},
                         {{-2214, -1915, -32}, 15., TEXT("country-road"), 1, -20.},
                         {{-750, -370, 175}, 15., TEXT("country-clouds"), 1, 9.},
                         {{-750, -370, 770}, 15., TEXT("inside-clouds"), 1, 3.},
                         {{-750, -370, 2350}, 15., TEXT("above-clouds"), 1, -22.},
                         {{-1525, -1310, 134}, 16., TEXT("country-storm"), 1, 0.},
                         {{-1150, 838, 30}, 18., TEXT("country-shower"), 0, -6.}};
  constexpr int FramesPerView = 24;
  const int View = InspectionFrame / FramesPerView;
  if (View >= UE_ARRAY_COUNT(Views))
    return false;
  if (InspectionFrame % FramesPerView == 0)
  {
    if (auto *HUD = Cast<AFlyingFlightHUD>(PC.GetHUD()))
      HUD->bShow = false;
    auto *Camera = PC.GetWorld()->SpawnActor<ACameraActor>();
    const FTransform Local = Scene->GetActorTransform();
    const FVector Eye = Views[View].Eye;
    const FRotator Rotation = FRotator(Views[View].Pitch, (-Eye).Rotation().Yaw, 0.);
    Camera->SetActorLocationAndRotation(Local.TransformPosition(100. * Eye),
                                        Local.TransformRotation(Rotation.Quaternion()));
    PC.SetViewTarget(Camera);
    Scene->FlightLandscape->Update(*Scene, Eye);
    FlightState Observer = State;
    Observer.east = Eye.X;
    Observer.south = Eye.Y;
    Observer.up = Eye.Z;
    auto Settings = Climate;
    Settings.season = Views[View].Season;
    auto LocalWeather = Weather;
    if (FCString::Strstr(Views[View].Name, TEXT("clouds")))
    {
      LocalWeather.coverage = .68;
      LocalWeather.base = 930;
      LocalWeather.depth = 1200;
    }
    if (View == UE_ARRAY_COUNT(Views) - 1)
    {
      LocalWeather.rain = 3.;
      LocalWeather.coverage = .4;
      LocalWeather.wetness = .8;
    }
    double Moment = (Steps + InspectionFrame) / 240.;
    if (FCString::Strstr(Views[View].Name, TEXT("country-storm")))
    {
      Observer.heading = Rotation.Yaw + 90.;
      LocalWeather.rain = 20.;
      LocalWeather.coverage = 1.;
      LocalWeather.base = 800.;
      LocalWeather.depth = 2850.;
      LocalWeather.wetness = .75;
      // Capture the first discharge as a separate view after crossing the cloud layer.
      WeatherView.Update(*Scene, LocalWeather, Observer, Moment, Views[View].Hour, Settings);
      Moment += 1.1;
    }
    else if (View == UE_ARRAY_COUNT(Views) - 1)
      Moment += 2.;
    WeatherView.Update(*Scene, LocalWeather, Observer, Moment, Views[View].Hour, Settings);
    Scene->FlightLandscape->Update(*Scene, Eye);
  }
  if (InspectionFrame % FramesPerView == FramesPerView - 2)
    FScreenshotRequest::RequestScreenshot(Folder() / FString(Views[View].Name) + TEXT(".png"), false, false);
  ++InspectionFrame;
  return true;
}

void FRegionalFlight::Tick(AActor &Owner, double Delta, FFlyingCoreSimStateSnapshot &Snapshot,
                           FFlyingCoreSimImmutableStateSnapshot &Immutable,
                           FFlyingAircraftInstrumentSnapshot &Instruments)
{
  auto *PC = Owner.GetWorld()->GetFirstPlayerController();
  if (!PC)
    return;
  if (bCheck && InspectionFrame && !bFinished)
  {
    if (!InspectLandscape(*PC))
      Finish(true);
    return;
  }
  if (bCheck && Steps && !bFinished)
  {
    if (!Scene.IsValid() || PC->GetViewTarget() != &Owner)
    {
      Finish(false);
      return;
    }
    // Previous frame's actor pose was applied through ECEF and Cesium.
    const FVector Expected =
        Scene->GetActorTransform().TransformPosition(100. * FVector(State.east, State.south, State.up));
    PeakErrorCm = FMath::Max(PeakErrorCm, FVector::Dist(Expected, Owner.GetActorLocation()));
    if (PeakErrorCm > 1.)
    {
      UE_LOG(LogTemp, Error, TEXT("LKCTRE visual mismatch %.6f cm"), PeakErrorCm);
      Finish(false);
      return;
    }
  }
  if (bFinished && bFromMenu) return;
  if (bFinished)
  {
    GEngine->AddOnScreenDebugMessage(401, 1, FColor::Yellow, TEXT("Flight ended   |   R   Restart"));
    if (PC->WasInputKeyJustPressed(EKeys::R))
      PC->ConsoleCommand(TEXT("RestartLevel"));
    return;
  }
  auto &Aircraft = *CastChecked<AFlyingCoreSimAircraftActor>(&Owner);
  if (!bReplay && Panel.Active &&
      (PC->WasInputKeyJustPressed(EKeys::F6) || PC->WasInputKeyJustPressed(EKeys::F7)))
    Panel.SetActive(Aircraft, *PC, false);
  if (!bReplay && SystemPage < 0 && WeatherRow < 0 && !bExterior &&
      PC->WasInputKeyJustPressed(EKeys::RightMouseButton))
    Panel.SetActive(Aircraft, *PC, !Panel.Active);
  if (PC->WasInputKeyJustPressed(EKeys::C) ||
      (bCheck && (Steps == 240 * 9 || Steps == 240 * 20 || Steps == 240 * 28 || Steps == 240 * 137 ||
                  Steps == 240 * 147 || Steps == 240 * 230 || Steps == 240 * 252)))
  {
    if (Panel.Active)
      Panel.SetActive(Aircraft, *PC, false);
    bExterior = !bExterior;
    Orbit = 0;
    CastChecked<AFlyingCoreSimAircraftActor>(&Owner)->SetCockpitCameraMode(
        bExterior ? EFlyingCockpitCameraMode::ExteriorOrbit : EFlyingCockpitCameraMode::Pilot);
  }
  else if (SystemPage >= 0)
  {
  } // Mouse input belongs to the systems overlay.
  else if (bExterior && !bCheck)
    Orbit += PC->GetInputAnalogKeyState(EKeys::MouseX) * 2;
  else if (Panel.Active)
    Panel.Update(Aircraft, *PC, Controls, State);
  else if (!bCheck)
  {
    float X = 0, Y = 0;
    PC->GetInputMouseDelta(X, Y);
    PilotView.Yaw = FMath::Clamp(PilotView.Yaw + X * 2., -128., 128.);
    PilotView.Pitch = FMath::Clamp(PilotView.Pitch + Y * 2., -78., 67.);
    if (PC->WasInputKeyJustPressed(EKeys::MiddleMouseButton))
      PilotView = FRotator(-13., 0., 0.);
    CastChecked<AFlyingCoreSimAircraftActor>(&Owner)->GetActiveCameraComponent()->SetRelativeRotation(
        PilotView);
  }
  if (bInputCheck && !bReplay)
  {
    // Exercise the real player controller, including edge-triggered switches.
    auto Key = [&](FKey K, EInputEvent Event) {
      PC->InputKey(FInputKeyEventArgs(nullptr, FInputDeviceId::CreateFromInternalId(0), K, Event,
                                      FPlatformTime::Cycles64()));
    };
    auto Move = [&](FKey K, float Amount) {
      PC->InputKey(FInputKeyEventArgs(nullptr, FInputDeviceId::CreateFromInternalId(0), K, Amount, .05f, 1,
                                      FPlatformTime::Cycles64()));
    };
    auto Capture = [&](const TCHAR *Name) {
      const auto Pose =
          CastChecked<AFlyingCoreSimAircraftActor>(&Owner)->GetActiveCameraComponent()->GetRelativeRotation();
      UE_LOG(LogTemp, Display, TEXT("LKCTRE view %s yaw %.2f pitch %.2f"), Name, Pose.Yaw, Pose.Pitch);
      FScreenshotRequest::RequestScreenshot(Folder() / FString::Printf(TEXT("wx-%s.png"), Name), false,
                                            false);
    };
    switch (Steps)
    {
    case 24:
      Key(EKeys::T, IE_Pressed);
      break;
    case 36:
      Key(EKeys::T, IE_Released);
      break;
    case 72:
      Key(EKeys::LeftShift, IE_Pressed);
      break;
    case 96:
      Key(EKeys::T, IE_Pressed);
      break;
    case 108:
      Key(EKeys::T, IE_Released);
      Key(EKeys::LeftShift, IE_Released);
      break;
    case 1440:
    case 1824:
      Key(EKeys::N, IE_Pressed);
      break;
    case 1452:
    case 1836:
      Key(EKeys::N, IE_Released);
      break;
    case 1704:
      FScreenshotRequest::RequestScreenshot(Folder() / TEXT("clock-rain-night.png"), false, false);
      break;
    case 3360:
    case 3408:
    case 3456:
    case 3504:
    case 3552:
      Key(EKeys::V, IE_Pressed);
      break;
    case 3372:
    case 3420:
    case 3468:
    case 3516:
    case 3564:
      Key(EKeys::V, IE_Released);
      break;
    case 240:
    case 1200:
    case 2280:
    case 3240:
      Key(EKeys::P, IE_Pressed);
      break;
    case 252:
    case 1212:
    case 2292:
    case 3252:
      Key(EKeys::P, IE_Released);
      break;
    case 540:
      Move(EKeys::MouseX, 350.f);
      Move(EKeys::MouseY, 130.f);
      break;
    case 912:
      Capture(TEXT("scattered"));
      break;
    case 984:
    case 4164:
      Key(EKeys::MiddleMouseButton, IE_Pressed);
      break;
    case 996:
    case 4176:
      Key(EKeys::MiddleMouseButton, IE_Released);
      break;
    case 1968:
      Capture(TEXT("rain"));
      break;
    // Enter chase view in the rain and test the actual HUD toggle before
    // returning to the cockpit for the remaining weather and panel checks.
    case 1992:
    case 2220:
      Key(EKeys::C, IE_Pressed);
      break;
    case 2004:
    case 2232:
      Key(EKeys::C, IE_Released);
      break;
    case 2052:
    case 2148:
      Key(EKeys::H, IE_Pressed);
      break;
    case 2064:
    case 2160:
      Key(EKeys::H, IE_Released);
      break;
    case 2028:
    case 2112:
    case 2196:
      FScreenshotRequest::RequestScreenshot(Folder() / (Steps == 2028   ? TEXT("exterior-rain.png")
                                                        : Steps == 2112 ? TEXT("exterior-hidden.png")
                                                                        : TEXT("exterior-restored.png")),
                                            false, false);
      break;
    case 3060:
      Capture(TEXT("fog"));
      break;
    case 3888:
      Capture(TEXT("clear"));
      break;
    case 3900:
      Key(EKeys::H, IE_Pressed);
      Move(EKeys::MouseX, 110.f);
      Move(EKeys::MouseY, -160.f);
      break;
    case 3912:
      Key(EKeys::H, IE_Released);
      break;
    case 4140:
      Capture(TEXT("panel"));
      break;
    case 120:
      Key(EKeys::I, IE_Pressed);
      break;
    case 132:
      Key(EKeys::I, IE_Released);
      break;
    case 1080:
      Key(EKeys::B, IE_Pressed);
      Key(EKeys::W, IE_Pressed);
      break;
    case 1092:
      Key(EKeys::B, IE_Released);
      break;
    case 1320:
      Key(EKeys::W, IE_Released);
      break;
    case 2040:
      Key(EKeys::D, IE_Pressed);
      break;
    case 2124:
      Key(EKeys::D, IE_Released);
      break;
    case 2640:
      Key(EKeys::SpaceBar, IE_Pressed);
      Key(EKeys::S, IE_Pressed);
      break;
    case 3000:
      Key(EKeys::S, IE_Released);
      Key(EKeys::I, IE_Pressed);
      break;
    case 3012:
      Key(EKeys::I, IE_Released);
      break;
    }
    if (Steps >= 4320)
    {
      const int Frame = (Steps - 4320) / 12;
      if (Frame == 0)
        Key(EKeys::SpaceBar, IE_Released);
      Panel.Exercise(*PC, Frame);
      if (Frame == 166 || Frame == 240)
        FScreenshotRequest::RequestScreenshot(
            Folder() / (Frame == 166 ? TEXT("panel-controls.png") : TEXT("panel-power.png")), false, false);
      if (Frame == 604)
        FScreenshotRequest::RequestScreenshot(Folder() / TEXT("panel-reference.png"), false, false);
      if (Frame == 622 || Frame == 623)
        Key(EKeys::N, Frame == 622 ? IE_Pressed : IE_Released);
      if (Frame == 674 || Frame == 675 || Frame == 710 || Frame == 711 || Frame == 768 || Frame == 769 ||
          Frame == 802 || Frame == 803)
        Key(EKeys::C, Frame % 2 ? IE_Released : IE_Pressed);
      if (Frame == 642 || Frame == 664 || Frame == 700 || Frame == 794)
      {
        const TCHAR *CaptureName = Frame == 642   ? TEXT("lights-panel.png")
                                   : Frame == 664 ? TEXT("lights-pilot.png")
                                   : Frame == 700 ? TEXT("lights-on.png")
                                                  : TEXT("lights-off.png");
        FScreenshotRequest::RequestScreenshot(Folder() / CaptureName, false, false);
      }
      auto Tap = [&](int At, FKey K) {
        if (Frame == At || Frame == At + 1)
          Key(K, Frame == At ? IE_Pressed : IE_Released);
      };
      Tap(816, EKeys::N);
      Tap(818, EKeys::F6);
      for (int I = 0; I < 4; ++I)
        Tap(822 + 4 * I, EKeys::Right);
      Tap(858, EKeys::Enter);
      Tap(864, EKeys::C);
      Tap(890, EKeys::F7);
      Tap(904, EKeys::Two);
      Tap(908, EKeys::K);
      Tap(920, EKeys::Three);
      Tap(984, EKeys::X);
      Tap(988, EKeys::K);
      Tap(1012, EKeys::X);
      Tap(924, EKeys::Right);
      Tap(930, EKeys::Left);
      Tap(936, EKeys::Four);
      Tap(940, EKeys::Right);
      Tap(952, EKeys::Right);
      Tap(958, EKeys::F7);
      if (Frame == 900 || Frame == 918 || Frame == 928 || Frame == 948)
        FScreenshotRequest::RequestScreenshot(Folder() / FString::Printf(TEXT("systems-%d.png"), Frame),
                                              false, false);
      Tap(1020, EKeys::F6);
      Tap(1024, EKeys::Right);
      Tap(1028, EKeys::Right);
      Tap(1032, EKeys::Enter);
      Tap(1100, EKeys::F6);
      Tap(1104, EKeys::Right);
      Tap(1108, EKeys::Down);
      Tap(1112, EKeys::Right);
      Tap(1116, EKeys::Up);
      Tap(1120, EKeys::Up);
      Tap(1124, EKeys::Right);
      Tap(1128, EKeys::Up);
      Tap(1132, EKeys::Right);
      Tap(1136, EKeys::Up);
      Tap(1140, EKeys::Right);
      Tap(1144, EKeys::Enter);
      // Return to the same daytime exterior camera in clear weather on ECO.
      Tap(1170, EKeys::F6);
      Tap(1174, EKeys::Up);
      Tap(1178, EKeys::Left);
      Tap(1182, EKeys::Up);
      Tap(1186, EKeys::Left);
      Tap(1190, EKeys::Up);
      Tap(1194, EKeys::Left);
      Tap(1198, EKeys::Enter);
      Tap(1326, EKeys::C);
      if (Frame == 886 || Frame == 1290)
        FScreenshotRequest::RequestScreenshot(
            Folder() / (Frame == 886 ? TEXT("climate-flash.png") : TEXT("climate-clear.png")), false, false);
      if (Frame == 850 || Frame == 962 || Frame == 1090 || Frame == 1164)
      {
        const TCHAR *Name = Frame == 850    ? TEXT("climate-settings.png")
                            : Frame == 962  ? TEXT("climate-storm.png")
                            : Frame == 1090 ? TEXT("climate-winter.png")
                                            : TEXT("climate-autumn.png");
        FScreenshotRequest::RequestScreenshot(Folder() / Name, false, false);
      }
      Tap(1330, EKeys::F6);
      Tap(1332, EKeys::Up);
      Tap(1334, EKeys::Up);
      Tap(1336, EKeys::Right);
      Tap(1338, EKeys::Enter);
      // Operate the cold start through the same key events and panel rows as a player.
      Tap(1350, EKeys::F7);
      Tap(1352, EKeys::Enter);
      for (int I = 0; I < 4; ++I)
      {
        Tap(1358 + 4 * I, EKeys::Down);
        if (I < 3)
          Tap(1360 + 4 * I, I == 2 ? EKeys::Left : EKeys::Right);
      }
      for (int I = 0; I < 20; ++I)
      {
        Tap(1372 + 2 * I, EKeys::Right);
        Tap(1570 + 2 * I, EKeys::Left);
      }
      if (Frame == 1416 || Frame == 1421)
        Key(EKeys::W, Frame == 1416 ? IE_Pressed : IE_Released);
      Tap(1424, EKeys::I);
      if (Frame == 1432 || Frame == 1540)
        Key(EKeys::J, Frame == 1432 ? IE_Pressed : IE_Released);
      for (int I = 0; I < 5; ++I)
      {
        Tap(1542 + 2 * I, EKeys::Down);
        Tap(1558 + 2 * I, EKeys::Up);
      }
      Tap(1552, EKeys::Right);
      Tap(1556, EKeys::Left);
      Tap(1734, EKeys::I);
      Tap(1740, EKeys::One);
      Tap(1744, EKeys::Enter);
      Tap(1750, EKeys::F7);
      if (Frame >= 3940)
      {
        UE_LOG(LogTemp, Display, TEXT("LKCTRE panel returned %d"),
               !Panel.Active && Aircraft.GetCockpitCameraMode() == EFlyingCockpitCameraMode::Pilot);
        Finish(true);
        return;
      }
    }
  }
  if (!bReplay)
    ReadInput(*PC, bInputCheck ? .05 : Delta);
  // Once all controller events have been sent, run a weather change
  // at one simulated second per frame. Keep the 240 Hz physics step.
  const double InputTicks = Steps >= 4320 + 1800 * 12 ? 240. : 12.;
  Accumulator += bCheck ? 120. : bInputCheck ? InputTicks : FMath::Min(Delta, .25) * 240.;
  while (Accumulator >= 1)
  {
    if (bReplay)
    {
      int64 Offset = Header + int64(Steps) * Stride;
      if (Offset == Commands.Num())
      {
        if (bCheck && InspectLandscape(*PC))
          return;
        Finish(true);
        return;
      }
      FMemory::Memcpy(&Controls, Commands.GetData() + Offset, sizeof(Controls));
      if (Stride > sizeof(Controls))
        Sky = FlightSky(Commands[Offset + sizeof(Controls)]);
      if (bPanelRecording)
      {
        FMemory::Memcpy(&Panel.State, Commands.GetData() + Offset + sizeof(Controls) + sizeof(Sky),
                        sizeof(Panel.State));
        if (!Panel.State.Valid())
        {
          Finish(false);
          return;
        }
      }
    }
    if (bSystemsRecording)
    {
      const auto *Record = Commands.GetData() + Header + int64(Steps) * Stride;
      FMemory::Memcpy(&Command, Record + sizeof(Controls) + sizeof(Sky) + sizeof(Panel.State),
                      sizeof(Command));
      if (!Command.Valid())
      {
        Finish(false);
        return;
      }
    }
    if (bClockRecording)
    {
      const auto *Payload = Commands.GetData() + Header + int64(Steps) * Stride + Stride -
                            sizeof(Clock.Ticks) - sizeof(Clock.Mode);
      if (bClimateRecording)
      {
        FMemory::Memcpy(&Climate, Payload - sizeof(Climate), sizeof(Climate));
        if (!Climate.Valid())
        {
          Finish(false);
          return;
        }
      }
      FMemory::Memcpy(&Clock.Ticks, Payload, sizeof(Clock.Ticks));
      Clock.Mode = Payload[sizeof(Clock.Ticks)];
      if (!Clock.Valid())
      {
        Finish(false);
        return;
      }
    }
    else
    {
      // The reference circuit predates clock recordings. Fit a full day into
      // the airborne portion, then restore real time before the approach.
      if (bCheck && (Steps == 60 * 240 || Steps == 204 * 240))
        Clock.Mode = Steps == 60 * 240 ? 2 : 0;
      Clock.Step();
    }
    if (!bReplay && Climate.evolving && Steps >= NextWeather)
    {
      static constexpr FlightSky Front[] = {FlightSky::Scattered, FlightSky::Showers, FlightSky::Rain,
                                            FlightSky::Storm,     FlightSky::Rain,    FlightSky::Fog,
                                            FlightSky::Scattered, FlightSky::Clear};
      ChooseSky(Front[WeatherStage++ % UE_ARRAY_COUNT(Front)]);
      NextWeather = Steps + 240 * 90;
    }
    if (!Step(Model, &Controls, &State, Sky, &Weather, Panel.State.FuelMixture(), Panel.State.Switches,
              &Climate, &Command, &Panel.Instruments, Clock.Ticks))
    {
      Finish(false);
      return;
    }
    if (Receiver.IsValid() && (!Panel.Instruments.com || Channel != Command.com || Steps >= RadioUntil))
    {
      RadioUntil = 0;
      if (Receiver->IsPlaying())
        Receiver->Stop();
    }
    if (Command.transmission != LastTransmission)
    {
      LastTransmission = Command.transmission;
      Transmit(*PC);
    }
    if (Sound.IsValid())
      Sound->SampleContact(State);
    if (Recorder)
    {
      Recorder->Serialize(&Controls, sizeof(Controls));
      Recorder->Serialize(&Sky, sizeof(Sky));
      Recorder->Serialize(&Panel.State, sizeof(Panel.State));
      Recorder->Serialize(&Command, sizeof(Command));
      Recorder->Serialize(&Climate, sizeof(Climate));
      Recorder->Serialize(&Clock.Ticks, sizeof(Clock.Ticks));
      Recorder->Serialize(&Clock.Mode, sizeof(Clock.Mode));
    }
    if (Steps % 24 == 0 || (bCheck && Header + (Steps + 1) * int64(Stride) == Commands.Num()))
    {
      const auto &Z = Panel.Instruments;
      const auto Live = Panel.PoweredState();
      WriteLine(
          *Telemetry,
          FString::Printf(
              TEXT("%d,%.6f,%.6f,%.6f,%.5f,%.5f,%.5f,%.6f,%.6f,%.4f,%.0f,%.0f,%"
                   ".6f,%.6f,%.0f,%d,%.5f,%.5f,%.1f,%.3f,%.5f,%.4f,%.4f,%.3f,%.4f,%.0f,%.2f,%d,%d,%u,%"
                   "u,%d,%d,%.3f,%.3f,%d,%.6f,%d,%d,%d,%d,%d,%d,%d,%.2f,%.3f"),
              Steps + 1, State.east, State.south, State.up, State.roll, State.pitch, State.heading,
              State.airspeed, State.vertical, State.rpm, State.wow, State.runway, State.agl,
              State.groundSpeed, State.running, int(Sky), Weather.wind[0], Weather.wind[1],
              Weather.visibility, Weather.rain, Weather.friction, Controls.throttle, Panel.State.Mixture,
              Controls.flaps, Controls.trim, Controls.ignition, Controls.brakeLeft,
              int(Panel.State.IsOn(TrainerPanel::Master)), int(Panel.State.IsOn(TrainerPanel::Fuel)),
              Panel.State.Switches, Panel.State.Options, Panel.State.Page[0], Panel.State.Page[1],
              Live.Output(2), Live.Output(3), Panel.State.Heading, Clock.Ticks / 240., Clock.Rate(),
              int(Live.ExteriorPower(TrainerPanel::Nav)), int(Live.ExteriorPower(TrainerPanel::Landing)),
              Climate.season, Climate.manual, Climate.evolving, Climate.detail, Weather.base,
              Weather.coverage) +
              FString::Printf(
                  TEXT(",%.4f,%.4f,%.3f,%.4f,%.4f,%.4f,%.6f,%.3f,%.3f,%.3f,%.3f,%.2f,%.2f,%.2f,%.3f,%.3f,%."
                       "4f,%.4f,%.3f,%.3f,%.3f,%.3f,%.0f,%.0f,%.0f,%.0f,%d,%u,%.3f,%.0f,%d,%d,%d\n"),
                  Z.left, Z.right, Z.flow, Z.mass, Z.cg, Z.lateral, Z.ah, Z.volts, Z.amps, Z.load,
                  Z.alternator, Z.cht, Z.oil, Z.psi, Z.derate, Z.alpha, Z.spin, Z.induced, Z.thermal, Z.wake,
                  Z.crosswind, Z.impact, Z.bounces, Z.ap, Z.gps, Z.com, Command.com, Command.faults, Z.flaps,
                  Z.starter, Command.magnetos, Command.selector, Command.manual));
      if (bFromMenu && Steps % 240 == 0) Telemetry->Flush();
    }
    if (!bReplay && Command.ap && !Panel.Instruments.ap)
    {
      Notice = State.wow || State.agl < 25                           ? TEXT("AP OFF   /   LOW ALTITUDE")
               : !Panel.Instruments.avionics                         ? TEXT("AP OFF   /   AVIONICS")
               : Command.ap == 2 && !Panel.Instruments.gps           ? TEXT("AP OFF   /   GPS")
               : Command.ap == 2 && Panel.Instruments.distance < 140 ? TEXT("AP OFF   /   ARRIVAL")
                                                                     : TEXT("AP DISCONNECTED");
      NoticeUntil = Steps + 720;
      Command.ap = 0;
    }
    Steps++;
    Accumulator--;
  }
  if (!Steps)
    return;
  if (Scene.IsValid() && Scene->FlightLandscape)
    Scene->FlightLandscape->Update(*Scene, FVector(State.east, State.south, State.up));
  const auto &Z = Panel.Instruments;
  Panel.ManualStart = Command.manual != 0;
  FlightInput Actual = Controls;
  Actual.aileron = Z.aileron;
  Actual.elevator = Z.elevator;
  Actual.rudder = Z.rudder;
  Actual.flaps = Z.flaps;
  Snapshot.bValid = Immutable.bValid = true;
  Snapshot.StepIndex = Immutable.StepIndex = Steps;
  Snapshot.SimulationTimeSeconds = Immutable.SimulationTimeSeconds = Steps / 240.;
  auto &Atmosphere = Snapshot.Weather;
  Atmosphere.StaticPressurePascal = Weather.pressure;
  Atmosphere.TemperatureKelvin = Weather.temperature;
  Atmosphere.DensityKgPerCubicMeter = Weather.density;
  Atmosphere.RelativeHumidityNorm = Weather.humidity;
  Atmosphere.WindNedMetersPerSecond = VectorOf(Weather.wind);
  Atmosphere.TurbulenceNedMetersPerSecond = VectorOf(Weather.turbulence);
  Atmosphere.VisibilityMeters = Weather.visibility;
  Atmosphere.CloudCoverageNorm = Weather.coverage;
  Atmosphere.PrecipitationRateMmPerHour = Weather.rain;
  Atmosphere.SurfaceWetnessNorm = Weather.wetness;
  Atmosphere.RunwayFrictionScale = Weather.friction;
  if (Scene.IsValid())
    WeatherView.Update(*Scene, Weather, State, Snapshot.SimulationTimeSeconds, Clock.Hours(), Climate);
  if (Sound.IsValid())
  {
    const bool bPaved = State.wow && !State.runway && Scene.IsValid() && Scene->FlightLandscape &&
                        Scene->FlightLandscape->OnAsphalt(State.east, State.south);
    const bool bSnow = Climate.season == 3 || (!Climate.manual && Sky == FlightSky::Snow);
    Sound->Publish(State, Controls, Panel, Weather, bSnow, bExterior, WeatherView.SkyBounce, bPaved,
                   Power(Model));
  }
  Snapshot.EcefPositionMeters = Immutable.EcefPositionMeters = VectorOf(State.ecef);
  Snapshot.EcefVelocityMetersPerSecond = Immutable.EcefVelocityMetersPerSecond = VectorOf(State.velocity);
  Snapshot.BodyToEcef = Immutable.BodyToEcef =
      FRotationMatrix::MakeFromXY(VectorOf(State.forward), VectorOf(State.right)).ToQuat();
  auto Q = Immutable.BodyToEcef;
  Snapshot.BodyToEcefQuaternionXyzw = FVector4(Q.X, Q.Y, Q.Z, Q.W);
  Instruments.bValid = true;
  Instruments.Sequence = Steps;
  Instruments.Engine.Rpm = State.rpm;
  Instruments.Electrical.bBatteryOnline = Z.volts >= 19 && !(Command.faults & BatteryFault);
  Instruments.IndicatedAirspeedMetersPerSecond = State.airspeed;
  Instruments.IndicatedAltitudeMeters =
      State.up + flying::core_sim::selected_package_runtime().current().origin_height_m;
  Instruments.VerticalSpeedMetersPerSecond = State.vertical;
  Instruments.AttitudeRollDegrees = State.roll;
  Instruments.AttitudePitchDegrees = State.pitch;
  Instruments.MagneticHeadingDegrees = State.heading;
  if (auto *HUD = Cast<AFlyingFlightHUD>(PC->GetHUD()))
  {
    if (PC->WasInputKeyJustPressed(EKeys::H))
      HUD->bShow = !HUD->bShow;
    static const TCHAR *Presets[] = {TEXT("CLEAR"), TEXT("SCATTERED"), TEXT("RAIN"), TEXT("FOG"),
                                     TEXT("STORM"), TEXT("SHOWERS"),   TEXT("SNOW")};
    HUD->Departure = Departure;
    HUD->SceneFolder = SceneFolder;
    HUD->Runway = Runway;
    HUD->RunwayHeading = RunwayHeading;
    HUD->RunwayLength = RunwayLength;
    HUD->Destination = Destination;
    HUD->bMovingMap = bMovingMap || (bCheck && Steps == 240 * 96);
    HUD->SystemPage = SystemPage;
    HUD->SystemRow = SystemRow;
    HUD->Pointer = Pointer;
    HUD->Setup = Command;
    HUD->Systems = Z;
    HUD->Switches = Panel.State.Switches;
    HUD->RadioMessage = Steps < RadioUntil && Z.com ? RadioMessage : FString();
    HUD->Notice = Steps < NoticeUntil ? Notice : FString();
    HUD->Flight = State;
    HUD->Controls = Actual;
    HUD->Mixture = Panel.State.FuelMixture();
    HUD->Weather = Weather;
    HUD->WeatherRow = WeatherRow;
    HUD->Climate = Climate;
    HUD->Sky = Climate.manual && WeatherRow < 0 ? TEXT("CUSTOM") : Presets[int(Sky)];
    HUD->LocalTime = Clock.Readout();
    HUD->TimeRate = Clock.SpeedLabel();
    HUD->Status = Z.volts < 19 && !State.running     ? TEXT("BAT OFF")
                  : Z.starter                        ? TEXT("CRANK")
                  : Panel.State.FuelMixture() <= 0   ? TEXT("FUEL OFF")
                  : !Controls.ignition               ? (Command.manual ? TEXT("IGN OFF") : TEXT("I   START"))
                  : Command.manual && !State.running ? TEXT("J   START")
                  : !State.running && Z.starved      ? TEXT("NO FUEL")
                  : Controls.brakeLeft > .1          ? TEXT("BRAKE")
                  : State.wow                        ? TEXT("GROUND")
                                                     : TEXT("FLIGHT");
    HUD->bExterior = bExterior;
    if (bExterior)
    {
      HUD->AltitudeMsl = Instruments.IndicatedAltitudeMeters;
    }
    else
    {
      HUD->Wind = FString::Printf(TEXT("%.1f m/s   %.1f km"), VectorOf(Weather.wind).Size2D(),
                                  Weather.visibility * .001);
      HUD->Numbers[0] = FString::Printf(TEXT("%.0f"), State.airspeed * 1.94384);
      HUD->Numbers[1] = FString::Printf(TEXT("%.1f"), State.agl);
      HUD->Numbers[2] = FString::Printf(TEXT("%+.1f"), State.vertical);
      HUD->Numbers[3] = FString::Printf(TEXT("%03.0f"), State.heading);
      HUD->Numbers[4] = FString::Printf(TEXT("%.0f"), State.rpm);
      HUD->Numbers[5] = FString::Printf(TEXT("%.0f%%"), 100 * Controls.throttle);
      HUD->Numbers[6] = FString::Printf(TEXT("%.0f%%"), 100 * Actual.flaps);
    }
  }
  if (bCheck)
    Orbit = Steps >= 240 * 53 && Steps <= 240 * 61     ? -51.
            : Steps >= 240 * 165 && Steps <= 240 * 174 ? -131.
                                                       : 0.;
  CastChecked<AFlyingCoreSimAircraftActor>(&Owner)->UpdateTrainer(
      Delta, State, Orbit, Actual, Weather, Snapshot.SimulationTimeSeconds, Panel, WeatherView.SkyBounce);
  if (bCheck && Steps == 240 * 96)
    FScreenshotRequest::RequestScreenshot(Folder() / TEXT("gps-airborne.png"), false, false);
  static constexpr int CaptureSeconds[] = {5,   15,  26,  30,  46,  60,  94,  110, 112,
                                           115, 132, 143, 161, 164, 173, 204, 250, 256};
  if (bCheck && Steps % 240 == 0 && MakeArrayView(CaptureSeconds).Contains(Steps / 240))
    FScreenshotRequest::RequestScreenshot(Folder() / FString::Printf(TEXT("flight-%d.png"), Steps / 240),
                                          !bExterior, false);
}
