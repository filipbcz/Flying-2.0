#pragma once

#include "CoreMinimal.h"
#include "Engine/DataAsset.h"
#include "GameFramework/Actor.h"
#include "FlyingRegionalWorld.generated.h"

class UStaticMesh;
class UStaticMeshComponent;
class UHierarchicalInstancedStaticMeshComponent;
class UExponentialHeightFogComponent;
class UAudioComponent;
class USoundBase;

USTRUCT(BlueprintType)
struct FFlyingRegionalCropBatch
{
  GENERATED_BODY()

  UPROPERTY(EditAnywhere, Category="Flying|Regional World")
  FName Species;
  UPROPERTY(EditAnywhere, Category="Flying|Regional World")
  TObjectPtr<UStaticMesh> Mesh;
  UPROPERTY(EditAnywhere, Category="Flying|Regional World")
  TArray<FTransform> Instances;
};

UCLASS(BlueprintType)
class FLYINGPRESENTATION_API UFlyingRegionalWorldAssets : public UDataAsset
{
  GENERATED_BODY()
public:
  UPROPERTY(EditAnywhere, BlueprintReadOnly, AssetRegistrySearchable, Category="Flying|Regional World")
  FString PackageId;
  UPROPERTY(EditAnywhere, BlueprintReadOnly, AssetRegistrySearchable, Category="Flying|Regional World")
  FString ManifestSha256;
#if WITH_EDITOR
  UFUNCTION(BlueprintCallable, Category="Flying|Authoring")
  static void RemapFlightArt(const TMap<UObject*, UObject*>& Art);
#endif
  UPROPERTY(EditAnywhere, BlueprintReadOnly, Category="Flying|Regional World")
  FVector OriginLongitudeLatitudeHeight;
  UPROPERTY(EditAnywhere, BlueprintReadOnly, Category="Flying|Regional World")
  TArray<TObjectPtr<UStaticMesh>> Meshes;
  UPROPERTY(EditAnywhere, BlueprintReadOnly, Category="Flying|Regional World")
  TObjectPtr<UStaticMesh> VegetationMesh;
  UPROPERTY(EditAnywhere, BlueprintReadOnly, Category="Flying|Regional World")
  TArray<FTransform> VegetationInstances;
  UPROPERTY(EditAnywhere, BlueprintReadOnly, Category="Flying|Regional World")
  TObjectPtr<UStaticMesh> GrassMesh;
  UPROPERTY(EditAnywhere, BlueprintReadOnly, Category="Flying|Regional World")
  TArray<FTransform> GrassInstances;
  UPROPERTY(EditAnywhere, BlueprintReadOnly, Category="Flying|Regional World")
  TArray<FFlyingRegionalCropBatch> CropBatches;
  UPROPERTY(EditAnywhere, BlueprintReadOnly, Category="Flying|Regional World")
  TObjectPtr<USoundBase> WindSound;
};

UCLASS()
class FLYINGPRESENTATION_API AFlyingRegionalWorld : public AActor
{
  GENERATED_BODY()
public:
  AFlyingRegionalWorld();
  bool bTrainerScene = false;
  bool bCatalogScene = false;
  TSharedPtr<class FFlightLandscape> FlightLandscape;
  void BeginPlay() override;
  void Tick(float DeltaSeconds) override;
  UPROPERTY(EditAnywhere, BlueprintReadOnly, Category="Flying|Regional World")
  TObjectPtr<UFlyingRegionalWorldAssets> Assets;
  UPROPERTY(VisibleAnywhere, BlueprintReadOnly, Category="Flying|Regional World")
  FString Diagnostic;
  UFUNCTION(BlueprintCallable, Category="Flying|Regional World")
  bool SynchronizeSelectedPackage();
  UFUNCTION(BlueprintPure, Category="Flying|Regional World")
  int32 GetLoadedMeshCount() const { return MeshComponents.Num(); }
  UFUNCTION(BlueprintPure, Category="Flying|Regional World")
  int32 GetVegetationInstanceCount() const;
  UFUNCTION(BlueprintPure, Category="Flying|Regional World")
  int32 GetGrassInstanceCount() const;
  UFUNCTION(BlueprintPure, Category="Flying|Regional World")
  int32 GetCropInstanceCount(FName Species) const;
  UFUNCTION(BlueprintCallable, Category="Flying|Regional World")
  void SetDusk(bool bEnabled);
private:
  void ClearMeshes();
  void UpdateGeoreference();
  void UpdateEnvironment();
  bool bDusk = false;
  uint64 ObservedGeneration = MAX_uint64;
  UPROPERTY(Transient)
  TArray<TObjectPtr<UStaticMeshComponent>> MeshComponents;
  UPROPERTY(Transient)
  TMap<FName, TObjectPtr<UHierarchicalInstancedStaticMeshComponent>> CropComponents;
  UPROPERTY(VisibleAnywhere)
  TObjectPtr<UHierarchicalInstancedStaticMeshComponent> Vegetation;
  UPROPERTY(VisibleAnywhere)
  TObjectPtr<UHierarchicalInstancedStaticMeshComponent> Grass;
  UPROPERTY(VisibleAnywhere)
  TObjectPtr<UExponentialHeightFogComponent> RegionalFog;
  UPROPERTY(VisibleAnywhere)
  TObjectPtr<UAudioComponent> RegionalWind;
};
