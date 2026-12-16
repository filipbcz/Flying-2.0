#pragma once
#include "Components/SynthComponent.h"
#include "TrainerPanel.h"
#include "FlightSoundMix.h"
#include "FlightAudioSynth.generated.h"

struct FFlightAudioShared;

UCLASS(Transient)
class UFlightAudioSynth : public USynthComponent
{
  GENERATED_BODY()
public:
  UFlightAudioSynth(const FObjectInitializer &Init);
  void Configure(bool bRecord);
  void SampleContact(const FlightState &Flight);
  void Publish(const FlightState &Flight, const FlightInput &Input, const FTrainerPanel &Panel,
               const FlightWeather &Weather, bool bSnow, bool bOutside, float SkyBounce, bool bPaved,
               double PowerHP);
  bool FinishCapture(const FString &Path);

protected:
  ISoundGeneratorPtr CreateSoundGenerator(const FSoundGeneratorInitParams &Params) override;

private:
  TSharedPtr<FFlightAudioShared, ESPMode::ThreadSafe> Shared;
  FlightSound::Controls Voice;
  uint32 Switches = 0;
  int32 Held = INDEX_NONE, AirSteps = 0;
  double PreviousSpeed = 0, Vertical = 0, Flaps = 0, Compression = 0;
  float MaxPower = 0;
  bool bReady = false, bIgnition = false, bRunning = false;
};
