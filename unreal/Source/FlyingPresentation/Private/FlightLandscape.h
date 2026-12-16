#pragma once
#include "CoreMinimal.h"
#include "FlightLights.h"
#include "FlightCountry.h"

class AFlyingRegionalWorld;
class UHierarchicalInstancedStaticMeshComponent;

// All terrain, buildings, trees and plant coordinates remain resident for the
// entire flight.
class FFlightLandscape
{
public:
  bool Load(AFlyingRegionalWorld &Region, const FString &Folder, const FString &Identity);
  void Update(AFlyingRegionalWorld &Region, const FVector &Eye);
  void Conditions(const FVector &Eye, double Seconds, const FlightWeather &W, const FlightClimate &C,
                  float Day);
  TArray<FVector2D> Boundary;
  bool OnAsphalt(double East, double South) const;
  void UpdateLighting(const FVector &Eye, float Elevation, double Hours);

private:
  struct FPlant
  {
    int16 X, Y, Z;
    uint8 Kind, Seed;
  };
  using FGroup = TWeakObjectPtr<UHierarchicalInstancedStaticMeshComponent>;
  struct FPlot
  {
    FVector3f Anchor;
    TArray<FPlant> Plants;
    FGroup Groups[4];
    bool Visible = false;
  };
  // Only for tyre noise. Ground contact and friction remain under CoreSim.
  struct FRoad
  {
    FVector2D A, B;
    double HalfWidth;
  };
  TMap<FIntPoint, TArray<FRoad>> Pavement;
  FFlightCountry Country;
  float LastWet = -1;
  int LastSeason = -1;
  double LastWave = -1;
  FGroundLights Lighting;
  TWeakObjectPtr<class UMaterialInstanceDynamic> Facades;
  TArray<FPlot> Plots;
  TArray<FGroup> Pool, AirfieldCrops;
  FVector LastEye = FVector(1.e9);
  UStaticMesh *Models[4]{};
};
