#pragma once
#include "CoreMinimal.h"
#include "../../../../core_sim/regional_flight/flight.h"

class UMaterialInstanceDynamic;
class UInstancedStaticMeshComponent;
class UProceduralMeshComponent;
class ULocalFogVolumeComponent;
class UStaticMesh;

struct FFlightCountry
{
  bool Load(AActor &Owner, const FString &Folder, const uint8 *SurfaceHash);
  void Forest(AActor &Owner, UStaticMesh *Original, const TArray<FTransform> &Roots);
  void Update(const FVector &Eye, double Seconds, const FlightWeather &Weather, const FlightClimate &Climate,
              float Day);

private:
  struct FRoute
  {
    int Kind;
    float Speed;
    TArray<FVector> P;
    TArray<double> Distance;
  };
  TArray<FRoute> Routes;
  TArray<FVector> Vents;
  TArray<TWeakObjectPtr<ULocalFogVolumeComponent>> Fog;
  TWeakObjectPtr<UStaticMesh> Trees[3];
  TWeakObjectPtr<UMaterialInstanceDynamic> Foliage[2];
  TWeakObjectPtr<UInstancedStaticMeshComponent> Moving[8];
  TWeakObjectPtr<UProceduralMeshComponent> Plumes;
  int LastSeason = -1;
  double LastUpdate = -1.;
  float FogLevel = -1;
};
