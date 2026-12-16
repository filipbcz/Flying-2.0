#include "FlightWeatherView.h"
#include "Components/AudioComponent.h"
#include "Components/DirectionalLightComponent.h"
#include "Components/PostProcessComponent.h"
#include "Engine/World.h"
#include "FlyingRegionalWorld.h"
#include "GameFramework/PlayerController.h"
#include "ProceduralMeshComponent.h"
#include "Sound/SoundWaveProcedural.h"
#include "flying/core_sim/selected_package.hpp"

namespace
{
// Blend several bands of filtered noise. A short crack is followed by
// rolling low frequencies and delayed returns from the surrounding hills.
USoundWaveProcedural *Rumble(UObject *Owner, int Seed)
{
  constexpr int Hz = 24000;
  constexpr int Duration = 6;
  auto *Wave = NewObject<USoundWaveProcedural>(Owner);
  Wave->SetSampleRate(Hz);
  Wave->NumChannels = 1;
  Wave->Duration = Duration;
  Wave->bLooping = false;
  TArray<int16> Samples;
  Samples.SetNumUninitialized(Hz * Duration);
  FRandomStream Noise(Seed);
  double Low = 0, Mid = 0, Bass = 0;
  for (int I = 0; I < Samples.Num(); ++I)
  {
    double T = double(I) / Hz;
    const double White = Noise.FRandRange(-1, 1);
    Low += .031 * (White - Low);
    Mid += .165 * (White - Mid);
    Bass += .009 * (Low - Bass);
    const double Roll = (1. + .33 * FMath::Sin(11. * T) + .25 * FMath::Sin(4.5 * T)) * FMath::Exp(-.81 * T);
    const double Crack = FMath::Exp(-16. * T) + .24 * FMath::Exp(-11. * FMath::Abs(T - .52));
    double Value = ((Low - Bass) * 2.65 * Roll + (Mid + .3 * White) * Crack) * FMath::Min(1., T * 250.);
    Samples[I] = int16(FMath::Clamp(Value, -1., 1.) * 22000.);
  }
  Wave->QueueAudio(reinterpret_cast<const uint8 *>(Samples.GetData()), Samples.Num() * sizeof(int16));
  return Wave;
}
} // namespace

void FFlightWeatherView::Effects(AFlyingRegionalWorld &Region, const FlightWeather &W,
                                 const FlightState &State, double Time, const FlightClimate &Climate)
{
  const FVector Eye = 100. * FVector(State.east, State.south, State.up);
  if (auto *PC = Region.GetWorld()->GetFirstPlayerController())
  {
    FVector Origin;
    FRotator Rotation;
    PC->GetPlayerViewPoint(Origin, Rotation);
    const auto Forward = Region.GetActorTransform().InverseTransformVectorNoScale(Rotation.Vector());
    Glare->BlendWeight = FMath::SmoothStep(.924, .998, FVector::DotProduct(Forward, Sunward)) *
                         (1 - FMath::SmoothStep(.08, .38, Sunward.Z)) *
                         FMath::SmoothStep(-.025, .045, Sunward.Z) * (1 - W.coverage);
  }
  // Arc on a cone around the anti-solar direction, clipped by terrain.
  const double Showers = (1 - FMath::SmoothStep(.44, .8, W.coverage)) * FMath::SmoothStep(.15, 2., W.rain) *
                         FMath::SmoothStep(.01, .12, Sunward.Z) *
                         (1 - FMath::SmoothStep(.52, .67, Sunward.Z));
  Bow->SetVisibility(!bSnow && Showers > .01);
  if (Bow->IsVisible())
  {
    const FVector Side = FVector::CrossProduct(-Sunward, FVector::UpVector).GetSafeNormal();
    const FVector Top = FVector::CrossProduct(Side, -Sunward);
    const FColor Palette[] = {{116, 72, 223}, {64, 139, 251}, {97, 217, 135}, {255, 233, 86},
                              {255, 147, 55}, {244, 76, 51},  {236, 70, 42}};
    TArray<FVector> P;
    TArray<FColor> ArcColors;
    TArray<int32> Faces;
    for (int I = 0; I <= 64; ++I)
    {
      const double A = PI * (I / 64. - .5);
      const auto D = Top * FMath::Cos(A) + Side * FMath::Sin(A);
      for (int J = 0; J < 7; ++J)
      {
        const double R = FMath::DegreesToRadians(39.8 + J * .44);
        const auto V = D * FMath::Sin(R) - Sunward * FMath::Cos(R);
        int B = P.Add(V * 185000.);
        auto Tint = Palette[J];
        Tint.A = uint8(52 * Showers * FMath::SmoothStep(0., .09, V.Z) * FMath::Sin(PI * J / 6));
        ArcColors.Add(Tint);
        if (I && J)
          Faces.Append({B - 8, B - 7, B, B - 8, B, B - 1});
      }
    }
    Bow->SetRelativeLocation(Eye);
    if (Bow->GetProcMeshSection(0))
      Bow->UpdateMeshSection(0, P, {}, TArray<FVector2D>(), ArcColors, {});
    else
      Bow->CreateMeshSection(0, P, Faces, {}, TArray<FVector2D>(), ArcColors, {}, false);
  }

  if (W.rain < 13 || bSnow)
    NextStrike = -1;
  else if (NextStrike < 0)
    NextStrike = Time + 1.;
  else if (Time >= NextStrike)
  {
    FRandomStream Random(612 + Strike++);
    const double Distance = Random.FRandRange(980, 2750);
    const double Bearing = FMath::DegreesToRadians(State.heading - 90. + Random.FRandRange(-19, 19));
    const FVector Radial(FMath::Cos(Bearing), FMath::Sin(Bearing), 0);
    const FVector Side(-Radial.Y, Radial.X, 0);
    // Keep vertices relative to the discharge, with its feet below terrain.
    // Cloud base is MSL, the component origin is local to the airport.
    const FVector Origin(Eye.X + Radial.X * Distance * 100., Eye.Y + Radial.Y * Distance * 100., 0.);
    const double BaseMSL = flying::core_sim::selected_package_runtime().current().origin_height_m;
    FVector Start(0., 0., FMath::Max(Eye.Z + 35000., (W.base - BaseMSL + 130.) * 100.));
    const double Drop = (Start.Z + 18000.) / 38.;
    Bolt->SetRelativeLocation(Origin);
    Bolt->SetVisibility(true);
    TArray<FVector> P;
    TArray<int32> Faces;
    TArray<FColor> Tint;
    auto Stroke = [&](FVector A, FVector B, double Radius) {
      int I = P.Num();
      const FVector Half = Side * Radius;
      P.Append({A - Half, A + Half, B + Half, B - Half});
      Faces.Append({I, I + 1, I + 2, I, I + 2, I + 3});
      for (int J = 0; J < 4; ++J)
        Tint.Add(FColor(205, 224, 255, 255));
    };
    for (int I = 0; I < 38; ++I)
    {
      const FVector End = Start + Side * Random.FRandRange(-1250, 1250) - FVector(0, 0, Drop);
      Stroke(Start, End, Distance * .124);
      if (I % 5 == 1)
      {
        FVector Spur = End;
        const double Sign = I % 2 ? 1. : -1.;
        for (int J = 0; J < 5; ++J)
        {
          const FVector Tip = Spur + Side * Sign * Random.FRandRange(900, 3700) - FVector(0, 0, Drop * .48);
          Stroke(Spur, Tip, Distance * .055);
          Spur = Tip;
        }
      }
      Start = End;
    }
    Bolt->CreateMeshSection(0, P, Faces, {}, TArray<FVector2D>(), Tint, {}, false);
    FlashAt = Time;
    ThunderAt = Time + Distance / 343.;
    NextStrike = Time + Random.FRandRange(12., 24.);
    UE_LOG(LogTemp, Display, TEXT("LKCTRE storm strike %.0f m, thunder delay %.2f s"), Distance,
           ThunderAt - Time);
  }
  const double Age = Time - FlashAt;
  const bool Flash = Age >= 0 && Age < .18 && W.rain >= 13 && !bSnow;
  Bolt->SetVisibility(Flash);
  const float Storm = bSnow ? 0.f : FMath::SmoothStep(7.f, 19.f, float(W.rain));
  Glare->Settings.AutoExposureBias = Storm > .01f ? (Flash ? .3f : -1.65f) : .82f;
  Glare->Settings.BloomIntensity = Storm > .01f && !Flash ? .18f : 1.35f;
  Glare->BlendWeight = FMath::Max(Glare->BlendWeight, Storm * (1.f - Night));
  if (Flash)
    Sun->SetIntensity(Brightness * (1.15 - .95 * Age / .18));
  if (ThunderAt >= 0 && Time >= ThunderAt)
  {
    ThunderAt = -1.;
    if (!Thunder.IsValid())
    {
      Thunder = NewObject<UAudioComponent>(&Region);
      Thunder->bAutoActivate = false;
      Thunder->bAutoDestroy = false;
      Thunder->bAllowSpatialization = false;
      Thunder->RegisterComponent();
    }
    Thunder->SetSound(Rumble(Thunder.Get(), Strike));
    Thunder->Play();
    UE_LOG(LogTemp, Display, TEXT("LKCTRE thunder playback requested"));
  }
  if (Thunder.IsValid() && Time > FlashAt + 15. && Thunder->IsPlaying())
    Thunder->Stop();
}
