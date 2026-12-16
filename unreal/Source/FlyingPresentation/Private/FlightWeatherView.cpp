#include "FlightWeatherView.h"
#include "Components/DirectionalLightComponent.h"
#include "Components/VolumetricCloudComponent.h"
#include "EngineUtils.h"
#include "FlyingRegionalWorld.h"
#include "FlightLandscape.h"
#include "Materials/MaterialInstanceDynamic.h"
#include "ProceduralMeshComponent.h"
#include "flying/core_sim/selected_package.hpp"

bool FFlightWeatherView::Initialize(AFlyingRegionalWorld &Region)
{
  auto *Template = LoadObject<UMaterialInterface>(
      nullptr,
      TEXT("/Engine/EngineSky/VolumetricClouds/m_SimpleVolumetricCloud_Inst.m_SimpleVolumetricCloud_Inst"));
  // The translucent vertex-colour material also supports thin precipitation streaks.
  auto *Drops = LoadObject<UMaterialInterface>(
      nullptr, TEXT("/Game/Flying/RegionalPreview/LKCTRE/Flight/M_PropellerArc.M_PropellerArc"));
  auto *Lightning = LoadObject<UMaterialInterface>(
      nullptr, TEXT("/Game/Flying/RegionalPreview/LKCTRE/Flight/M_StormBolt.M_StormBolt"));
  if (!Template || !Drops || !Lightning)
    return false;
  for (TActorIterator<AActor> It(Region.GetWorld()); It; ++It)
  {
    if (auto *Light = It->FindComponentByClass<UDirectionalLightComponent>())
    {
      if (!Sun.IsValid() || Light->Intensity > Brightness)
      {
        Sun = Light;
        Daylight = Light->GetLightColor();
        Brightness = Light->Intensity;
      }
    }
    if (auto *Existing = It->FindComponentByClass<UVolumetricCloudComponent>())
      Cloud = Existing;
  }
  if (!InitializeDaylight(Region, Drops))
    return false;
  if (!Cloud.IsValid())
  {
    Cloud = NewObject<UVolumetricCloudComponent>(&Region);
    Cloud->SetupAttachment(Region.GetRootComponent());
    Cloud->RegisterComponent();
  }
  CloudLayer = UMaterialInstanceDynamic::Create(Template, Cloud.Get());
  Cloud->SetMaterial(CloudLayer.Get());
  Cloud->SetVisibility(false);
  Cloud->SetViewSampleCountScale(.65f);
  Cloud->SetTracingMaxDistance(42.f);
  Cloud->SetShadowTracingDistance(8.f);
  CloudLayer->SetScalarParameterValue(TEXT("Layout_CloudGlobalScale"), 90.f);
  for (auto *FX : {&Bow, &Bolt})
  {
    *FX = NewObject<UProceduralMeshComponent>(&Region);
    auto *Comp = FX->Get();
    Comp->SetupAttachment(Region.GetRootComponent());
    Comp->SetCollisionEnabled(ECollisionEnabled::NoCollision);
    Comp->SetCanEverAffectNavigation(false);
    Comp->SetCastShadow(false);
    Comp->SetMaterial(0, FX == &Bolt ? Lightning : Drops);
    Comp->SetVisibility(false);
    Comp->RegisterComponent();
  }
  Rain = NewObject<UProceduralMeshComponent>(&Region);
  Rain->SetupAttachment(Region.GetRootComponent());
  Rain->SetCollisionEnabled(ECollisionEnabled::NoCollision);
  Rain->SetCanEverAffectNavigation(false);
  Rain->SetCastShadow(false);
  Rain->SetMaterial(0, Drops);
  Rain->RegisterComponent();
  FRandomStream Random(411);
  for (int I = 0; I < 4200; ++I)
    Seeds.Emplace(Random.FRand(), Random.FRand(), Random.FRand());
  UE_LOG(LogTemp, Display, TEXT("LKCTRE weather ready, sun %s intensity %.3f"), *GetNameSafe(Sun.Get()),
         Brightness);
  return true;
}

void FFlightWeatherView::Update(AFlyingRegionalWorld &Region, const FlightWeather &W,
                                const FlightState &State, double Time, double Hours,
                                const FlightClimate &Climate)
{
  const double Delta = Time - LastTime;
  LastTime = Time;
  const float Cover = W.coverage;
  if (Quality != Climate.detail)
  {
    Quality = Climate.detail;
    Cloud->SetViewSampleCountScale(Quality ? .75f : .33f);
    Cloud->SetShadowViewSampleCountScale(Quality ? .55f : .22f);
    Cloud->SetTracingMaxDistance(Quality ? 42.f : 24.f);
    Sun->CloudShadowMapResolutionScale = Quality ? .75f : .4f;
    Sun->CloudShadowRaySampleCountScale = Quality ? .4f : .18f;
    Sun->MarkRenderStateDirty();
  }
  if (Cover != LastCoverage || W.base != LastBase || W.depth != LastDepth)
  {
    LastCoverage = Cover;
    LastBase = W.base;
    LastDepth = W.depth;
    if (bool(Sun->bCastCloudShadows) != (Cover > .05f))
    {
      Sun->bCastCloudShadows = Cover > .05f;
      Sun->MarkRenderStateDirty();
    }
    const float Overcast = FMath::SmoothStep(.45f, .99f, Cover);
    Cloud->SetVisibility(Cover > .02f);
    const double Origin = flying::core_sim::selected_package_runtime().current().origin_height_m;
    Cloud->SetLayerBottomAltitude(FMath::Max(.03, (W.base - Origin) * .001));
    Cloud->SetLayerHeight(W.depth * .001);
    CloudLayer->SetScalarParameterValue(TEXT("Cloud_GlobalCoverage"), -1.0f + Cover * 1.72f);
    CloudLayer->SetScalarParameterValue(TEXT("Cloud_GlobalDensity"), .006f + .024f * Overcast);
    CloudLayer->SetScalarParameterValue(TEXT("StormClouds"), FMath::SmoothStep(.96f, 1.f, Cover));
    CloudLayer->SetVectorParameterValue(
        TEXT("Cloud_AlbedoColor"),
        FMath::Lerp(FLinearColor(.97f, .98f, 1.f), FLinearColor(.43f, .50f, .60f), Overcast));
  }
  UpdateDaylight(Region, W, State, Hours, Climate);
  bSnow = Climate.season == 3;
  Effects(Region, W, State, Time, Climate);
  if (Region.FlightLandscape)
    Region.FlightLandscape->Conditions(FVector(State.east, State.south, State.up), Time, W, Climate,
                                       1 - Night);
  const double Strength = FMath::Clamp(W.rain / (bSnow ? 5. : 9.), 0., 1.);
  Rain->SetVisibility(Strength > .01);
  if (Strength <= .01)
    return;

  // The drop volume wraps around the aircraft in local east/south/up space.
  // Advect with wind and gravity. Deterministic seeds avoid frame-to-frame flicker.
  const FVector Eye(State.east, State.south, State.up);
  const FVector Velocity(W.wind[1], -W.wind[0], bSnow ? -1.6 : -8.);
  Drift += Velocity * Delta;
  constexpr double Width = 32.;
  Vertices.Reset();
  Colors.Reset();
  const int N = Quality ? Seeds.Num() : 2400;
  for (int I = 0; I < N; ++I)
  {
    const auto &Seed = Seeds[I];
    FVector D = Seed * Width + Drift - Eye;
    for (int A = 0; A < 3; ++A)
      D[A] -= Width * FMath::FloorToDouble(D[A] / Width + .5);
    const double Range = D.Size();
    const float Opacity = (1. - .85 * Night) * Strength * FMath::SmoothStep(1.7, 3.8, Range) *
                          (1. - FMath::SmoothStep(10., 16., Range));
    const FVector Side =
        FVector::CrossProduct(Velocity, D).GetSafeNormal() * (bSnow ? 1.42 : .40 + .038 * Range);
    const FVector Tail = bSnow ? FVector(0, 0, -3.6) : Velocity * (1.9 + 1.6 * Seed.Z);
    const FVector Head =
        D * 100. + (bSnow ? FVector(30. * FMath::Sin(Time * 1.6 + I), 0, 0) : FVector::ZeroVector);
    Vertices.Add(Head - Side);
    Vertices.Add(Head + Side);
    Vertices.Add(Head - Tail);
    Colors.Add(bSnow ? FColor(237, 245, 255, uint8(200 * Opacity))
                     : FColor(160, 184, 207, uint8(92 * Opacity)));
    Colors.Add(bSnow ? FColor(237, 245, 255, uint8(200 * Opacity))
                     : FColor(160, 184, 207, uint8(92 * Opacity)));
    Colors.Add(FColor(190, 205, 225, 0));
  }
  Rain->SetRelativeLocation(Eye * 100.);
  if (!bHasRainMesh || Rain->GetProcMeshSection(0)->ProcVertexBuffer.Num() != Vertices.Num())
  {
    TArray<int32> Indices;
    for (int32 I = 0; I < Vertices.Num(); ++I)
      Indices.Add(I);
    Rain->CreateMeshSection(0, Vertices, Indices, {}, TArray<FVector2D>(), Colors, {}, false);
    bHasRainMesh = true;
  }
  else
    Rain->UpdateMeshSection(0, Vertices, {}, TArray<FVector2D>(), Colors, {});
}
