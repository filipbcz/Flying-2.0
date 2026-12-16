#include "FlightAudioSynth.h"
#include "Misc/FileHelper.h"
#include "Misc/ScopeLock.h"
#include "Sound/SoundGenerator.h"
#include <atomic>

// The render thread only sees a POD snapshot. If the game is publishing a
// new state, reuse the previous one for this buffer instead of blocking audio.
struct FFlightAudioShared
{
  FCriticalSection Guard;
  FlightSound::Controls Latest;
  TArray<float> Capture;
  std::atomic<int32> Written{0}, Rate{0};
};

namespace
{
class FFlightGenerator final : public ISoundGenerator
{
  TSharedRef<FFlightAudioShared, ESPMode::ThreadSafe> Shared;
  FlightSound::Controls Target;
  FlightSound::Mixer Mixer;

public:
  FFlightGenerator(const TSharedRef<FFlightAudioShared, ESPMode::ThreadSafe> &Data, float Rate)
      : Shared(Data), Mixer(Rate)
  {
    Shared->Rate.store(FMath::RoundToInt(Rate));
  }
  int32 GetNumChannels() const override
  {
    return 2;
  }
  int32 OnGenerateAudio(float *Out, int32 NumSamples) override
  {
    if (Shared->Guard.TryLock())
    {
      Target = Shared->Latest;
      Shared->Guard.Unlock();
    }
    Mixer.render(Target, Out, NumSamples / 2);
    if (NumSamples % 2)
      Out[NumSamples - 1] = 0;
    if (!Shared->Capture.IsEmpty())
    {
      const int32 At = Shared->Written.load();
      const int32 N = FMath::Min(NumSamples, Shared->Capture.Num() - At);
      if (N > 0)
      {
        FMemory::Memcpy(Shared->Capture.GetData() + At, Out, N * sizeof(float));
        Shared->Written.store(At + N);
      }
    }
    return NumSamples;
  }
};
} // namespace

UFlightAudioSynth::UFlightAudioSynth(const FObjectInitializer &Init) : Super(Init)
{
  NumChannels = 2;
  bAutoActivate = false;
  bAllowSpatialization = false;
}
void UFlightAudioSynth::Configure(bool bRecord)
{
  Shared = MakeShared<FFlightAudioShared, ESPMode::ThreadSafe>();
  if (bRecord)
    Shared->Capture.SetNumUninitialized(48000 * 2 * 45);
}
ISoundGeneratorPtr UFlightAudioSynth::CreateSoundGenerator(const FSoundGeneratorInitParams &Params)
{
  if (!Shared || Params.SampleRate <= 0 || Params.NumChannels != 2)
    return {};
  UE_LOG(LogTemp, Display, TEXT("LKCTRE stereo flight audio %.0f Hz"), Params.SampleRate);
  return MakeShared<FFlightGenerator, ESPMode::ThreadSafe>(Shared.ToSharedRef(), Params.SampleRate);
}

// Called at the physics rate to catch touchdowns between rendered frames.
void UFlightAudioSynth::SampleContact(const FlightState &Flight)
{
  if (!Flight.wow)
  {
    AirSteps = FMath::Min(AirSteps + 1, 240);
    PreviousSpeed = FMath::Max(-Flight.vertical, PreviousSpeed * .965);
  }
  else
  {
    if (AirSteps >= 36)
    {
      ++Voice.contact;
      Voice.impact = FMath::Clamp(.15 + PreviousSpeed * .32, .15, 1.);
    }
    AirSteps = 0;
    PreviousSpeed = 0;
  }
  const double Strut = Flight.gear[0] + Flight.gear[1] + Flight.gear[2];
  const double Jolt = FMath::Abs(Flight.vertical - Vertical) * 3 + FMath::Abs(Strut - Compression) * 105;
  Voice.bumps = FMath::Max(Voice.bumps * .974f, float(FMath::Clamp(Jolt - .04, 0., 1.)));
  Vertical = Flight.vertical;
  Compression = Strut;
  if (bRunning && !Flight.running)
    ++Voice.cutoff;
  bRunning = Flight.running != 0;
}
void UFlightAudioSynth::Publish(const FlightState &Flight, const FlightInput &Input,
                                const FTrainerPanel &Panel, const FlightWeather &Weather, bool bSnow,
                                bool bOutside, float SkyBounce, bool bPaved, double PowerHP)
{
  const auto &P = Panel.State;
  const bool bKey = Input.ignition != 0;
  if (bReady)
  {
    const uint32 Changed = Switches ^ P.Switches;
    const bool Pressed = Panel.Held != Held && Panel.Held >= TrainerPanel::Master;
    const bool Moved = Flaps != Input.flaps;
    if (Changed || Pressed || bKey != bIgnition || Moved)
    {
      const int Part = Pressed             ? Panel.Held
                       : bKey != bIgnition ? int(TrainerPanel::Ignition)
                       : Changed ? int(TrainerPanel::Master) + int(FMath::CountTrailingZeros(Changed))
                                 : int(TrainerPanel::FlapsDown);
      const bool Small = Part >= TrainerPanel::Left && Part < TrainerPanel::Nav;
      Voice.switchPitch = (Small ? .64f : 1.04f) + .09f * (Part % 5);
      Voice.switchSide = Small                       ? (Part < TrainerPanel::Right ? -.27f : .32f)
                         : Part >= TrainerPanel::Nav ? .29f
                                                     : -.19f;
      ++Voice.switchEvent;
    }
    if (Moved)
      ++Voice.servo;
  }
  Flaps = Input.flaps;
  bIgnition = bKey;
  Switches = P.Switches;
  Held = Panel.Held;
  bReady = true;
  Voice.rpm = FMath::Clamp(Flight.rpm, 0., 5000.);
  Voice.powerHP = FMath::Clamp(PowerHP, 0., 240.);
  MaxPower = FMath::Max(MaxPower, Voice.powerHP);
  Voice.throttle = Input.throttle;
  Voice.combustion = Flight.running;
  Voice.starter = Panel.Instruments.starter;
  Voice.air = Flight.airspeed;
  Voice.roll = Flight.wow ? Flight.groundSpeed : 0;
  Voice.pavement = bPaved;
  Voice.brake = .5 * (Input.brakeLeft + Input.brakeRight);
  Voice.gust = FVector(Weather.turbulence[0], Weather.turbulence[1], Weather.turbulence[2]).Size();
  Voice.wind = FVector2D(Weather.wind[0], Weather.wind[1]).Size();
  Voice.rain = Weather.rain;
  Voice.snow = bSnow;
  Voice.nearGround = 1 - FMath::SmoothStep(3., 70., Flight.agl);
  Voice.daylight = FMath::SmoothStep(.04f, .8f, SkyBounce);
  Voice.outside = bOutside;
  FScopeLock Lock(&Shared->Guard);
  Shared->Latest = Voice;
}
bool UFlightAudioSynth::FinishCapture(const FString &Path)
{
  if (!Shared || Shared->Capture.IsEmpty())
    return true;
  const int32 N = Shared->Written.load();
  const int32 Rate = Shared->Rate.load();
  UE_LOG(LogTemp, Display,
         TEXT("LKCTRE audio check %d stereo frames at %d Hz, %.2f hp, %u clicks, %u contacts, %u cutoffs"),
         N / 2, Rate, MaxPower, Voice.switchEvent, Voice.contact, Voice.cutoff);
  if (Rate <= 0 || N < Rate * 2 || MaxPower <= 0 || !Voice.switchEvent)
    return false;
  const TArrayView<const uint8> Bytes(reinterpret_cast<const uint8 *>(Shared->Capture.GetData()),
                                      N * sizeof(float));
  return FFileHelper::SaveArrayToFile(Bytes, *Path);
}
