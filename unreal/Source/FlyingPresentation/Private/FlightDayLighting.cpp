#include "FlightWeatherView.h"
#include "Components/DirectionalLightComponent.h"
#include "Components/ExponentialHeightFogComponent.h"
#include "Components/PostProcessComponent.h"
#include "Components/SkyLightComponent.h"
#include "EngineUtils.h"
#include "FlyingRegionalWorld.h"
#include "FlightLandscape.h"
#include "ProceduralMeshComponent.h"
#include "flying/core_sim/selected_package.hpp"

bool FFlightWeatherView::InitializeDaylight(AFlyingRegionalWorld &Region, UMaterialInterface *Glow)
{
  if (!Sun.IsValid())
    return false;
  Sun->SetMobility(EComponentMobility::Movable);
  Sun->CloudShadowExtent = 9.f;
  Sun->CloudShadowStrength = .65f;
  Glare = NewObject<UPostProcessComponent>(&Region);
  Glare->SetupAttachment(Region.GetRootComponent());
  Glare->bUnbound = true;
  Glare->Settings.bOverride_BloomIntensity = true;
  Glare->Settings.BloomIntensity = 1.35f;
  Glare->Settings.bOverride_AutoExposureBias = true;
  Glare->Settings.AutoExposureBias = .82f;
  Glare->BlendWeight = 0.f;
  Glare->RegisterComponent();
  Sun->SetAtmosphereSunLight(true);
  Sun->SetAtmosphereSunLightIndex(0);
  Haze = Region.FindComponentByClass<UExponentialHeightFogComponent>();
  if (Haze.IsValid())
    Haze->SetFogHeightFalloff(.08f);
  for (TActorIterator<AActor> It(Region.GetWorld()); It; ++It)
    if (auto *Sky = It->FindComponentByClass<USkyLightComponent>())
    {
      Ambient = Sky;
      break;
    }
  if (!Ambient.IsValid())
  {
    Ambient = NewObject<USkyLightComponent>(&Region);
    Ambient->SetupAttachment(Region.GetRootComponent());
    Ambient->RegisterComponent();
  }
  AmbientBrightness = Ambient->Intensity;
  Ambient->SetMobility(EComponentMobility::Movable);
  Ambient->SetRealTimeCapture(true);

  Moon = NewObject<UDirectionalLightComponent>(&Region);
  Moon->SetupAttachment(Region.GetRootComponent());
  Moon->SetMobility(EComponentMobility::Movable);
  Moon->SetAtmosphereSunLight(true);
  Moon->SetAtmosphereSunLightIndex(1);
  Moon->SetLightColor(FLinearColor(.35f, .57f, 1.f));
  Moon->SetIntensity(0.f);
  Moon->SetCastShadows(false);
  Moon->RegisterComponent();

  // Limit dark adaptation so that moonlight never turns into daylight.
  Exposure = NewObject<UPostProcessComponent>(&Region);
  Exposure->SetupAttachment(Region.GetRootComponent());
  Exposure->bUnbound = true;
  Exposure->Settings.bOverride_AutoExposureMinBrightness = true;
  Exposure->Settings.AutoExposureMinBrightness = .16f;
  Exposure->Settings.bOverride_AutoExposureBias = true;
  Exposure->Settings.AutoExposureBias = -.82f;
  Exposure->Settings.bOverride_AutoExposureSpeedUp = true;
  Exposure->Settings.bOverride_AutoExposureSpeedDown = true;
  Exposure->Settings.AutoExposureSpeedUp = 7.f;
  Exposure->Settings.AutoExposureSpeedDown = 5.f;
  Exposure->BlendWeight = 0.f;
  Exposure->RegisterComponent();

  // Distant pinpoints on a viewer-centred dome, using the existing
  // translucent vertex colour material. No sky textures or network data.
  Stars = NewObject<UProceduralMeshComponent>(&Region);
  Stars->SetupAttachment(Region.GetRootComponent());
  Stars->SetCastShadow(false);
  Stars->SetCanEverAffectNavigation(false);
  Stars->SetCollisionEnabled(ECollisionEnabled::NoCollision);
  Stars->SetMaterial(0, Glow);
  Stars->SetVisibility(false);
  Stars->RegisterComponent();
  FRandomStream Random(80851);
  TArray<int32> Faces;
  for (int I = 0; I < 1950; ++I)
  {
    FVector D = Random.VRand();
    D.Z = FMath::Abs(D.Z);
    if (D.Z < .035)
      continue;
    const FVector P = D * 300000.;
    const double Strength = FMath::Pow(Random.FRand(), 4.f);
    const double Size = 155. + 310. * Strength;
    const FVector X = FVector::CrossProduct(D, FVector::UpVector).GetSafeNormal() * Size;
    const FVector Y = FVector::CrossProduct(D, X);
    const int32 V = StarPositions.Num();
    StarPositions.Append({P - X, P + Y, P + X, P - Y});
    Faces.Append({V, V + 1, V + 2, V, V + 2, V + 3});
    const float Alpha = (.26 + .72 * Strength) * FMath::SmoothStep(.035, .22, D.Z);
    const FColor Tint(Random.RandRange(186, 250), Random.RandRange(211, 250), 255, uint8(255 * Alpha));
    for (int K = 0; K < 4; ++K)
      StarColors.Add(Tint);
  }
  Stars->CreateMeshSection(0, StarPositions, Faces, {}, TArray<FVector2D>(), StarColors, {}, false);
  return true;
}

void FFlightWeatherView::UpdateDaylight(AFlyingRegionalWorld &Region, const FlightWeather &W,
                                        const FlightState &State, double Hours, const FlightClimate &Climate)
{
  // Representative days in local civil time. Keep the original day in summer.
  constexpr double Declination[] = {10., 20., -7., -20.};
  const double Offset = Climate.season == 3 ? 15. : 30.;
  // The regional frame is east, south, up, not Unreal's default compass.
  const auto &Package = flying::core_sim::selected_package_runtime().current();
  const double Lat = FMath::DegreesToRadians(Package.origin_latitude_deg);
  const double Dec = FMath::DegreesToRadians(Declination[Climate.season]);
  const double Angle = FMath::DegreesToRadians((Hours - 12.) * 15. + Package.origin_longitude_deg - Offset);
  const double Meridian = FMath::Cos(Dec) * FMath::Cos(Angle);
  const FVector ToSun(-FMath::Cos(Dec) * FMath::Sin(Angle),
                      FMath::Sin(Lat) * Meridian - FMath::Cos(Lat) * FMath::Sin(Dec),
                      FMath::Cos(Lat) * Meridian + FMath::Sin(Lat) * FMath::Sin(Dec));
  Sunward = ToSun;
  const FVector Direction = Region.GetActorTransform().TransformVectorNoScale(ToSun);
  const float Elevation = FMath::RadiansToDegrees(FMath::Asin(ToSun.Z));
  const float Cover = W.coverage;
  const float Overcast = FMath::SmoothStep(.45f, .99f, Cover);
  const float Transmission = 1.f - .34f * Cover - .53f * Overcast;
  const float Day = FMath::SmoothStep(-6.f, 12.f, Elevation);
  const float Sunset = (1.f - FMath::SmoothStep(0.f, 14.f, Elevation)) *
                       FMath::SmoothStep(-9.f, -2.f, Elevation) * (1.f - .77f * Overcast);
  Night = 1.f - FMath::SmoothStep(-10.f, -2.f, Elevation);
  SkyBounce = .025f + .975f * FMath::SmoothStep(-3.f, 18.f, Elevation);
  if (Region.FlightLandscape)
    Region.FlightLandscape->UpdateLighting(FVector(State.east, State.south, State.up), Elevation, Hours);
  const auto Noon = FMath::Lerp(Daylight, FLinearColor(.69f, .78f, .94f), Overcast);
  Sun->SetWorldRotation((-Direction).Rotation());
  Sun->SetLightColor(FMath::Lerp(Noon, FLinearColor(1.f, .48f, .19f), Sunset));
  Sun->SetIntensity(Brightness * Transmission * (1.f - Night) * (.43f + .57f * Day));
  Moon->SetWorldRotation(Direction.Rotation());
  Moon->SetIntensity(Brightness * .049f * Night * Transmission);
  Ambient->SetIntensity(AmbientBrightness * (1.f + .42f * Night));
  Exposure->BlendWeight = 1.f - FMath::SmoothStep(-3.f, 9.f, Elevation);
  if (Haze.IsValid())
  {
    const auto Sky = FMath::Lerp(FLinearColor(.005f, .010f, .018f), FLinearColor(.58f, .68f, .78f), Day);
    Haze->SetFogInscatteringColor(FMath::Lerp(Sky, FLinearColor(.103f, .051f, .034f), Sunset * .89f));
  }

  const float Alpha = Night * (1.f - Cover) * FMath::SmoothStep(1000.f, 18000.f, float(W.visibility));
  Stars->SetVisibility(Alpha > .01f);
  if (Alpha > .01f)
  {
    Stars->SetRelativeLocation(FVector(State.east, State.south, State.up) * 100.);
    Stars->SetRelativeRotation(FRotator(0., Hours * 15., 0.));
    if (FMath::Abs(Alpha - LastStarAlpha) > .01)
    {
      LastStarAlpha = Alpha;
      FadedStars = StarColors;
      for (auto &Color : FadedStars)
        Color.A = uint8(Color.A * Alpha);
      Stars->UpdateMeshSection(0, StarPositions, {}, TArray<FVector2D>(), FadedStars, {});
    }
  }
}
