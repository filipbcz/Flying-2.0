#pragma once
#include "../../../../core_sim/regional_flight/flight.h"
#include "CoreMinimal.h"
#include "FlightDayClock.h"
#include "FlightWeatherView.h"
#include "FlyingCoreSimBridge.h"
#include "FlyingCoreSimStateSnapshot.h"
#include "TrainerPanel.h"

class AFlyingRegionalWorld;
struct FRegionalFlight
{
  static bool Requested();
#if WITH_EDITOR
  static class AFlyingCoreSimAircraftActor* Launch(UWorld& World, const TSharedPtr<FRegionalFlight>& Trainer);
#endif
  bool Ready() const { return Model && !bFinished; }
  bool bFromMenu = false, bColdStart = false;
  FString Departure, Destination, SceneFolder;
  FString Runway = TEXT("15/33");
  double RunwayHeading = 146.979216, RunwayLength = 350.;
  FVector2D TargetLonLat{};
  FlightRoute Route{};
  TFunction<bool(double,double,double&)> CatalogHeight;
  TArray<FVector2D> Boundary;
  FString SceneIdentity;
  bool BindSurroundings(AFlyingRegionalWorld &Region);
  ~FRegionalFlight();
  void Start(AActor &Owner);
  void Tick(AActor &Owner, double Delta, FFlyingCoreSimStateSnapshot &Snapshot,
            FFlyingCoreSimImmutableStateSnapshot &Immutable, FFlyingAircraftInstrumentSnapshot &Instruments);

private:
  bool InspectLandscape(APlayerController &PC);
  int32 InspectionFrame = 0;
  void ReadInput(APlayerController &Controller, double Delta);
  void Finish(bool bSuccess);
  void *Library = nullptr;
  void *Model = nullptr;
  decltype(&StepTrainer) Step = nullptr;
  TrainerCommand Command{};
  bool bSystemsRecording = false;
  int32 SystemPage = -1, SystemRow = 0;
  FVector2D Pointer{0, 0};
  void DeckInput(APlayerController &PC);
  void SetCold();
  bool bMovingMap = false;
  unsigned LastTransmission = 0;
  void Transmit(APlayerController &PC);
  FString RadioMessage, Notice;
  int Channel = 0;
  double RadioUntil = 0, NoticeUntil = 0;
  TWeakObjectPtr<class UAudioComponent> Receiver;
  TWeakObjectPtr<class UFlightAudioSynth> Sound;
  decltype(&FlightPowerHP) Power = nullptr;
  decltype(&CloseFlight) Close = nullptr;
  decltype(&ReadStick) Stick = nullptr;
  FlightInput Controls{.12, 0, 0, 0, 1, 1, .4, 0, 0};
  FlightState State{};
  double Accumulator = 0;
  double Orbit = 0;
  FRotator PilotView{-13., 0., 0.};
  FlightSky Sky = FlightSky::Clear;
  void ChooseSky(FlightSky Next);
  void Conditions(APlayerController &PC);
  FlightClimate Climate{};
  int WeatherRow = -1, NextWeather = 0, WeatherStage = 0;
  bool bClimateRecording = false;
  FlightWeather Weather{};
  FFlightWeatherView WeatherView;
  FFlightDayClock Clock;
  bool bClockRecording = false;
  int32 Header = 64, Stride = sizeof(FlightInput);
  TWeakObjectPtr<AFlyingRegionalWorld> Scene;
  double PeakErrorCm = 0;
  int32 Steps = 0;
  FTrainerPanel Panel;
  double LastLever = -1;
  bool bPanelRecording = false;
  bool bExterior = false, bFinished = false, bReplay = false, bCheck = false, bInputCheck = false;
  int32 Joystick = -1, Pedals = -1;
  TArray<uint8> Commands;
  TUniquePtr<FArchive> Recorder;
  TUniquePtr<FArchive> Telemetry;
};
