#pragma once
#include "CoreMinimal.h"

class UMaterialInstanceDynamic;
class UProceduralMeshComponent;
class USpotLightComponent;
class UPointLightComponent;

struct FAircraftLights
{
  bool Create(AActor &Aircraft, UProceduralMeshComponent &Rudder);
  void Update(bool Nav, bool Landing);

private:
  TWeakObjectPtr<UProceduralMeshComponent> Positions, White, Lens;
  TArray<TWeakObjectPtr<UPointLightComponent>> Reflections;
  TWeakObjectPtr<USpotLightComponent> Beam;
};

struct FGroundLights
{
  bool Load(AActor &Region, FArchive &Data, const uint8 *SurfaceHash);
  void Update(const FVector &Eye, float Strength);
  TArray<TWeakObjectPtr<UMaterialInstanceDynamic>> StreetSurfaces;

private:
  TArray<FVector> Heads;
  TArray<TWeakObjectPtr<USpotLightComponent>> Pools;
  TWeakObjectPtr<UMaterialInstanceDynamic> StreetPower, StripPower;
  TWeakObjectPtr<UProceduralMeshComponent> Street, Edges, Ends[2], Reds[2];
  FVector Threshold[2]{};
  FVector PreviousEye{1.e9};
  double PoolRadius = 55000.;
  float PreviousStrength = -1.f;
};
