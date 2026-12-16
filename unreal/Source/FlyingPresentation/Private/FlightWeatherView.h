#pragma once
#include "../../../../core_sim/regional_flight/flight.h"
#include "CoreMinimal.h"

class AFlyingRegionalWorld;

// Only the LKCTRE flight owns these effects. The normal editor preview remains untouched.
class FFlightWeatherView
{
public:
  bool Initialize(AFlyingRegionalWorld &Region);
  float SkyBounce = 1.f;
  void Update(AFlyingRegionalWorld &Region, const FlightWeather &Weather, const FlightState &State,
              double Time, double Hours, const FlightClimate &Climate = {});

private:
  TWeakObjectPtr<class UVolumetricCloudComponent> Cloud;
  TWeakObjectPtr<class UMaterialInstanceDynamic> CloudLayer;
  TWeakObjectPtr<class UProceduralMeshComponent> Rain;
  bool InitializeDaylight(AFlyingRegionalWorld &Region, class UMaterialInterface *Glow);
  void UpdateDaylight(AFlyingRegionalWorld &Region, const FlightWeather &Weather, const FlightState &State,
                      double Hours, const FlightClimate &Climate);
  TWeakObjectPtr<class UDirectionalLightComponent> Sun, Moon;
  TWeakObjectPtr<class USkyLightComponent> Ambient;
  TWeakObjectPtr<class UExponentialHeightFogComponent> Haze;
  TWeakObjectPtr<class UPostProcessComponent> Exposure;
  TWeakObjectPtr<class UProceduralMeshComponent> Stars;
  TArray<FVector> StarPositions;
  TArray<FColor> StarColors, FadedStars;
  double LastStarAlpha = -1.;
  float AmbientBrightness = 1.f;
  void Effects(AFlyingRegionalWorld &Region, const FlightWeather &W, const FlightState &State, double Time,
               const FlightClimate &Climate);
  TWeakObjectPtr<class UProceduralMeshComponent> Bow, Bolt;
  TWeakObjectPtr<class UPostProcessComponent> Glare;
  TWeakObjectPtr<class UAudioComponent> Thunder;
  FVector Sunward = FVector::UpVector;
  double NextStrike = -1, FlashAt = -99, ThunderAt = -1, LastBase = -1, LastDepth = -1;
  int Quality = -1, Strike = 0;
  bool bSnow = false;
  float Night = 0.f;
  FLinearColor Daylight;
  float Brightness = 0;
  double LastCoverage = -1, LastTime = 0;
  FVector Drift = FVector::ZeroVector;
  TArray<FVector> Seeds;
  TArray<FVector> Vertices;
  TArray<FColor> Colors;
  bool bHasRainMesh = false;
};
