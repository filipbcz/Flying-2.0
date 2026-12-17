#include "FlyingRegionalWorld.h"
#include "FlightLandscape.h"

#include "CesiumGeoreference.h"
#include "Components/StaticMeshComponent.h"
#include "Components/HierarchicalInstancedStaticMeshComponent.h"
#include "Components/ExponentialHeightFogComponent.h"
#include "Components/AudioComponent.h"
#include "Components/DirectionalLightComponent.h"
#include "Engine/DirectionalLight.h"
#include "EngineUtils.h"
#include "FlyingCoreSimComponent.h"
#include "AssetRegistry/AssetRegistryModule.h"
#include "Modules/ModuleManager.h"
#include "Engine/StaticMesh.h"
#include "UObject/ConstructorHelpers.h"
#include "flying/core_sim/selected_package.hpp"
#include "flying/geo_terrain/geodesy.hpp"

#if WITH_EDITOR
#include "Serialization/ArchiveReplaceObjectRef.h"

void UFlyingRegionalWorldAssets::RemapFlightArt(const TMap<UObject*, UObject*>& Art)
{
  for (const auto& Entry : Art)
  {
    UObject* Asset = Entry.Value;
    if (!Asset || !Asset->GetPathName().StartsWith(TEXT("/Game/Flying/FlightLibrary/"))) continue;
    FArchiveReplaceObjectRef<UObject> Remap(Asset, Art, EArchiveReplaceObjectFlags::IgnoreOuterRef |
                                                      EArchiveReplaceObjectFlags::IgnoreArchetypeRef);
    Asset->MarkPackageDirty();
  }
}
#endif

AFlyingRegionalWorld::AFlyingRegionalWorld()
{
  PrimaryActorTick.bCanEverTick = true;
  RootComponent = CreateDefaultSubobject<USceneComponent>(TEXT("RegionalRoot"));
  if (FPackageName::DoesPackageExist(TEXT("/Game/Flying/Regional/DA_RegionalWorld")))
  {
    static ConstructorHelpers::FObjectFinder<UFlyingRegionalWorldAssets> SavedAssets(
      TEXT("/Game/Flying/Regional/DA_RegionalWorld.DA_RegionalWorld"));
    Assets = SavedAssets.Object;
  }
  Vegetation = CreateDefaultSubobject<UHierarchicalInstancedStaticMeshComponent>(TEXT("RegionalVegetation"));
  Vegetation->SetupAttachment(RootComponent);
  Vegetation->SetMobility(EComponentMobility::Movable);
  Vegetation->SetCollisionEnabled(ECollisionEnabled::NoCollision);
  Vegetation->SetCanEverAffectNavigation(false);
  Grass = CreateDefaultSubobject<UHierarchicalInstancedStaticMeshComponent>(TEXT("RegionalGrass"));
  Grass->SetupAttachment(RootComponent);
  Grass->SetMobility(EComponentMobility::Movable);
  Grass->SetCollisionEnabled(ECollisionEnabled::NoCollision);
  Grass->SetCanEverAffectNavigation(false);
  Grass->SetCastShadow(false);
  Grass->SetCullDistances(8000, 12000);
  RegionalFog = CreateDefaultSubobject<UExponentialHeightFogComponent>(TEXT("RegionalWeather"));
  RegionalFog->SetupAttachment(RootComponent);
  RegionalWind = CreateDefaultSubobject<UAudioComponent>(TEXT("RegionalWind"));
  RegionalWind->SetupAttachment(RootComponent);
  RegionalWind->bAutoActivate = false;
}

void AFlyingRegionalWorld::BeginPlay()
{
  Super::BeginPlay();
  SynchronizeSelectedPackage();
}

void AFlyingRegionalWorld::Tick(float DeltaSeconds)
{
  Super::Tick(DeltaSeconds);
  if (ObservedGeneration != flying::core_sim::selected_package_runtime().generation())
  {
    SynchronizeSelectedPackage();
  }
  UpdateGeoreference();
  UpdateEnvironment();
}

void AFlyingRegionalWorld::ClearMeshes()
{
  for (UStaticMeshComponent* Component : MeshComponents)
  {
    Component->DestroyComponent();
  }
  MeshComponents.Empty();
  for (const auto& Entry : CropComponents)
  {
    Entry.Value->DestroyComponent();
  }
  CropComponents.Empty();
  Vegetation->ClearInstances();
  Vegetation->SetStaticMesh(nullptr);
  Grass->ClearInstances();
  Grass->SetStaticMesh(nullptr);
  RegionalWind->Stop();
  RegionalWind->SetSound(nullptr);
  RegionalFog->SetVisibility(false);
}

bool AFlyingRegionalWorld::SynchronizeSelectedPackage()
{
  ClearMeshes();
  auto& Runtime = flying::core_sim::selected_package_runtime();
  ObservedGeneration = Runtime.generation();
  if (bCatalogScene)
  {
    RegionalFog->SetVisibility(true);
    return true;
  }
  try
  {
    const auto& Selected = Runtime.current();
    Runtime.revalidate();
    // Resolve saved content using the shared selection identity, never data-root defaults.
    const FString SelectedId = UTF8_TO_TCHAR(Selected.package_id.c_str());
    const FString SelectedHash = UTF8_TO_TCHAR(Selected.manifest_sha256.c_str());
    if (!Assets || Assets->PackageId != SelectedId || Assets->ManifestSha256 != SelectedHash)
    {
      Assets = nullptr;
      auto& Registry = FModuleManager::LoadModuleChecked<FAssetRegistryModule>(TEXT("AssetRegistry")).Get();
      FARFilter Filter;
      Filter.PackagePaths.Add(TEXT("/Game/Flying/Regional"));
      Filter.ClassPaths.Add(UFlyingRegionalWorldAssets::StaticClass()->GetClassPathName());
      Filter.bRecursivePaths = true;
      TArray<FAssetData> Candidates;
      Registry.GetAssets(Filter, Candidates);
      Candidates.Sort([](const FAssetData& A, const FAssetData& B) {
        return A.PackageName.LexicalLess(B.PackageName);
      });
      for (const FAssetData& Candidate : Candidates)
      {
        if (Candidate.GetTagValueRef<FString>(TEXT("PackageId")) == SelectedId &&
            Candidate.GetTagValueRef<FString>(TEXT("ManifestSha256")) == SelectedHash)
        {
          Assets = Cast<UFlyingRegionalWorldAssets>(Candidate.GetAsset());
          break;
        }
      }
    }
    if (!Assets || Assets->Meshes.IsEmpty() ||
        Assets->PackageId != UTF8_TO_TCHAR(Selected.package_id.c_str()) ||
        Assets->ManifestSha256 != UTF8_TO_TCHAR(Selected.manifest_sha256.c_str()) ||
        !Assets->OriginLongitudeLatitudeHeight.Equals(FVector(
          Selected.origin_longitude_deg, Selected.origin_latitude_deg, Selected.origin_height_m), 1e-7))
    {
      Diagnostic = TEXT("No audited saved world matches the selected installed package");
      return false;
    }
    for (UStaticMesh* Mesh : Assets->Meshes)
    {
      if (!Mesh)
      {
        ClearMeshes();
        Diagnostic = TEXT("Saved regional mesh dependency is missing");
        return false;
      }
      UStaticMeshComponent* Component = NewObject<UStaticMeshComponent>(this);
      Component->SetupAttachment(RootComponent);
      Component->SetMobility(EComponentMobility::Movable);
      Component->SetStaticMesh(Mesh);
      const bool bCropRows = Mesh->GetFName() == FName(TEXT("SM_LKCTRE_CropRows"));
      const bool bBuilding = Mesh->GetFName() == FName(TEXT("SM_LKCTRE_Buildings"));
      const bool bVisualOnly = bCropRows || bBuilding;
      Component->SetCollisionEnabled(bVisualOnly ? ECollisionEnabled::NoCollision : ECollisionEnabled::QueryOnly);
      if (bVisualOnly)
      {
        Component->SetCanEverAffectNavigation(false);
      }
      if (bCropRows)
      {
        Component->SetCastShadow(false);
        Component->SetCullDistance(80000.0f);
      }
      Component->RegisterComponent();
      MeshComponents.Add(Component);
    }
    // The flight groups the same trees by species alongside the surrounding tiles.
    if (!bTrainerScene && Assets->VegetationMesh && !Assets->VegetationInstances.IsEmpty())
    {
      Vegetation->SetStaticMesh(Assets->VegetationMesh);
      Vegetation->AddInstances(Assets->VegetationInstances, false, false);
    }
    if (Assets->GrassMesh && !Assets->GrassInstances.IsEmpty())
    {
      Grass->SetStaticMesh(Assets->GrassMesh);
      const bool bLkctreGrass = Assets->GrassMesh->GetFName() == FName(TEXT("SM_LKCTRE_Grass"));
      Grass->SetCullDistances(bLkctreGrass ? 6000 : 8000, 12000);
      Grass->AddInstances(Assets->GrassInstances, false, false);
    }
    for (const FFlyingRegionalCropBatch& Batch : Assets->CropBatches)
    {
      if (Batch.Species.IsNone() || !Batch.Mesh || Batch.Instances.IsEmpty() || CropComponents.Contains(Batch.Species))
      {
        ClearMeshes();
        Diagnostic = TEXT("Saved crop dependency is incomplete or duplicated");
        return false;
      }
      auto* Plants = NewObject<UHierarchicalInstancedStaticMeshComponent>(this);
      Plants->SetupAttachment(RootComponent);
      Plants->SetMobility(EComponentMobility::Movable);
      Plants->SetStaticMesh(Batch.Mesh);
      Plants->SetCollisionEnabled(ECollisionEnabled::NoCollision);
      Plants->SetCanEverAffectNavigation(false);
      Plants->SetCullDistances(8500, 15500);
      Plants->AddInstances(Batch.Instances, false, false);
      Plants->RegisterComponent();
      CropComponents.Add(Batch.Species, Plants);
    }
    if (Assets->WindSound && !bTrainerScene)
    {
      RegionalWind->SetSound(Assets->WindSound);
      RegionalWind->SetVolumeMultiplier(0.0f);
      if (GetWorld()->IsGameWorld()) RegionalWind->Play();
    }
    RegionalFog->SetVisibility(true);
    UpdateGeoreference();
    Diagnostic = TEXT("Saved regional world bound to selected package; CoreSim retains contact authority");
    return true;
  }
  catch (const std::exception& Error)
  {
    Diagnostic = UTF8_TO_TCHAR(Error.what());
    return false;
  }
}

void AFlyingRegionalWorld::UpdateGeoreference()
{
  if (!Assets || MeshComponents.IsEmpty()) return;
  const ACesiumGeoreference* Georeference = ACesiumGeoreference::GetDefaultGeoreference(this);
  if (!Georeference) return;
  const FVector Origin = Assets->OriginLongitudeLatitudeHeight;
  const auto Frame = flying::geo_terrain::make_local_tangent_frame(
    flying::geo_terrain::make_geodetic_degrees(Origin.Y, Origin.X,
      flying::geo_terrain::EllipsoidalHeight{Origin.Z}));
  const auto ToVector = [](const flying::geo_terrain::Vector3d& Value)
  {
    return FVector(Value.x, Value.y, Value.z);
  };
  const FVector Position = Georeference->TransformEarthCenteredEarthFixedPositionToUnreal(
    ToVector(Frame.origin_ecef.meters));
  const FVector East = Georeference->TransformEarthCenteredEarthFixedDirectionToUnreal(
    ToVector(Frame.east_unit_ecef)).GetSafeNormal();
  const FVector South = -Georeference->TransformEarthCenteredEarthFixedDirectionToUnreal(
    ToVector(Frame.north_unit_ecef)).GetSafeNormal();
  const FTransform RegionalTransform(FRotationMatrix::MakeFromXY(East, South).ToQuat(), Position);
  if (!GetActorTransform().Equals(RegionalTransform))
  {
    SetActorTransform(RegionalTransform);
  }
}

int32 AFlyingRegionalWorld::GetVegetationInstanceCount() const
{
  return Vegetation->GetInstanceCount();
}

int32 AFlyingRegionalWorld::GetGrassInstanceCount() const
{
  return Grass->GetInstanceCount();
}

int32 AFlyingRegionalWorld::GetCropInstanceCount(FName Species) const
{
  const auto* Component = CropComponents.Find(Species);
  return Component ? (*Component)->GetInstanceCount() : 0;
}

void AFlyingRegionalWorld::SetDusk(bool bEnabled)
{
  bDusk = bEnabled;
  for (TActorIterator<ADirectionalLight> It(GetWorld()); It; ++It)
  {
    UDirectionalLightComponent* Sun = It->FindComponentByClass<UDirectionalLightComponent>();
    if (!Sun) continue;
    It->SetActorRotation(bDusk ? FRotator(-4.0, -65.0, 0.0) : FRotator(-42.0, -35.0, 0.0));
    Sun->SetLightColor(
      bDusk ? FLinearColor(1.0f, 0.48f, 0.22f) : FLinearColor(1.0f, 0.96f, 0.88f));
    Sun->SetIntensity(bDusk ? 1200.0f : 60000.0f);
  }
}

void AFlyingRegionalWorld::UpdateEnvironment()
{
  if (!bCatalogScene && MeshComponents.IsEmpty()) return;
  for (TActorIterator<AActor> It(GetWorld()); It; ++It)
  {
    const UFlyingCoreSimComponent* Sim = It->FindComponentByClass<UFlyingCoreSimComponent>();
    if (!Sim) continue;
    const auto& Snapshot = Sim->GetCurrentSnapshot();
    if (!Snapshot.bValid) continue;
    const auto& Weather = Snapshot.Weather;
    // Beer-Lambert visibility proxy; physics and weather remain owned by CoreSim.
    const double FogScale = bTrainerScene ? 120.0 : 1500.0;
    RegionalFog->SetFogDensity(FMath::Clamp(FogScale / FMath::Max(Weather.VisibilityMeters, 100.0), 0.001, 0.5));
    if (!bTrainerScene)
      RegionalFog->SetFogInscatteringColor(bDusk ? FLinearColor(0.24f, 0.16f, 0.22f) : FLinearColor(0.58f, 0.68f, 0.78f));
    const float Wind = FMath::Clamp(Weather.WindNedMetersPerSecond.Size() / 20.0, 0.0, 1.0);
    RegionalWind->SetVolumeMultiplier(Wind * 0.18f);
    RegionalWind->SetPitchMultiplier(0.8f + Wind * 0.4f);
    break;
  }
}
