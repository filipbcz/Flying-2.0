#include "FlyingPilotGameMode.h"
#include "RegionalFlight.h"
#include "FlyingFlightHUD.h"
#include "FlyingCoreSimComponent.h"
#include "FlyingLocationMenu.h"

#include "CesiumGeoreference.h"
#include "Engine/World.h"
#include "EngineUtils.h"
#include "FlyingCoreSimAircraftActor.h"
#include "FlyingPresentationSettings.h"
#include "FlyingRegionalWorld.h"
#include "flying/core_sim/selected_package.hpp"

#if WITH_EDITOR
#include "Engine/StaticMesh.h"
#include "FlyingInstalledPackageLibrary.h"
#include "GameFramework/DefaultPawn.h"
#include "GameFramework/PlayerController.h"
#include "Misc/FileHelper.h"
#include "Misc/Paths.h"
#include "TimerManager.h"

namespace
{
void FrameRegionalPreview(UWorld& World, AFlyingRegionalWorld& Region, const UStaticMesh& Terrain)
{
  APlayerController* Controller = World.GetFirstPlayerController();
  ADefaultPawn* Pawn = Controller ? Cast<ADefaultPawn>(Controller->GetPawnOrSpectator()) : nullptr;
  if (!Pawn)
  {
    UE_LOG(LogTemp, Error, TEXT("Regional preview requires the editor's default player pawn"));
    return;
  }

  const FBoxSphereBounds Bounds = Terrain.GetBounds();
  const FTransform RegionTransform = Region.GetActorTransform();
  const FVector Target = RegionTransform.TransformPosition(Bounds.Origin);
  const FVector Camera = RegionTransform.TransformPosition(
    Bounds.Origin + FVector(-29000.0, 0.0, Bounds.BoxExtent.Z + 18500.0));
  const FRotator Rotation = (Target - Camera).Rotation();
  if (!Pawn->SetActorLocationAndRotation(Camera, Rotation, false, nullptr, ETeleportType::TeleportPhysics))
  {
    UE_LOG(LogTemp, Error, TEXT("Regional preview could not position the player above the terrain"));
    return;
  }
  Controller->SetControlRotation(Rotation);
  Controller->SetViewTarget(Pawn);
  UE_LOG(LogTemp, Display, TEXT("Regional preview ready: %d meshes, %d trees, %d grass instances; player at %s"),
    Region.GetLoadedMeshCount(), Region.GetVegetationInstanceCount(), Region.GetGrassInstanceCount(), *Camera.ToString());
}

AFlyingCoreSimAircraftActor* StartTrainer(UWorld& World, const TSharedPtr<FRegionalFlight>& Trainer, AFlyingRegionalWorld* Region)
{
  if (!Trainer->BindSurroundings(*Region)) return nullptr;
  auto* Aircraft = World.SpawnActorDeferred<AFlyingCoreSimAircraftActor>(
    AFlyingCoreSimAircraftActor::StaticClass(), FTransform::Identity);
  if (!Aircraft) return nullptr;
  auto* Simulation = Aircraft->FindComponentByClass<UFlyingCoreSimComponent>();
  Simulation->SetTrainer(Trainer);
  Aircraft->FinishSpawning(FTransform::Identity);
  if (!Trainer->Ready())
  {
    Aircraft->Destroy();
    return nullptr;
  }
  auto* Controller = World.GetFirstPlayerController();
  if (Controller && Aircraft)
  {
    Controller->bAutoManageActiveCameraTarget = false;
    Controller->ClientSetHUD(AFlyingFlightHUD::StaticClass());
    Controller->SetViewTarget(Aircraft);
    Controller->bShowMouseCursor = false;
    Controller->SetInputMode(FInputModeGameOnly());
    if (APawn* Player = Controller->GetPawn())
    {
      Player->DisableInput(Controller);
      Player->SetActorHiddenInGame(true);
      Player->SetActorEnableCollision(false);
    }
  }
  return Aircraft;
}

AFlyingCoreSimAircraftActor* StartRegionalPreview(UWorld& World, const TSharedPtr<FRegionalFlight>& Trainer)
{
  const FString Marker = FPaths::ProjectDir() / TEXT("../.forgemind-tmp/world-integration/player-preview.asset");
  FString AssetPath;
  if (Trainer)
    AssetPath = TEXT("/Game/Flying/RegionalPreview/LKCTRE/DA_RegionalWorld.DA_RegionalWorld");
  else if (!FFileHelper::LoadFileToString(AssetPath, *Marker))
  {
    UE_LOG(LogTemp, Error, TEXT("Regional preview asset marker is missing. Run the regional preview authoring script."));
    return nullptr;
  }
  AssetPath.TrimStartAndEndInline();
  if (!AssetPath.StartsWith(TEXT("/Game/Flying/RegionalPreview/")) ||
      !AssetPath.EndsWith(TEXT("/DA_RegionalWorld.DA_RegionalWorld")))
  {
    UE_LOG(LogTemp, Error, TEXT("Invalid regional preview asset path"));
    return nullptr;
  }
  auto* Assets = LoadObject<UFlyingRegionalWorldAssets>(nullptr, *AssetPath);
  UStaticMesh* Terrain = nullptr;
  if (Assets)
  {
    for (UStaticMesh* Mesh : Assets->Meshes)
    {
      if (Mesh && Mesh->GetFName() == FName(TEXT("SM_Terrain_LKCTRE_Detail")))
      {
        Terrain = Mesh;
        break;
      }
    }
  }
  if (!Terrain || Assets->PackageId.IsEmpty())
  {
    UE_LOG(LogTemp, Error, TEXT("Regional preview requires a saved detail mesh"));
    return nullptr;
  }

  FString Diagnostic;
  const FString DataRoot = FPaths::ConvertRelativePathToFull(FPaths::ProjectDir() / TEXT("../.forgemind-tmp/managed"));
  const FString PackageMarker = FPaths::ProjectDir() / TEXT("../.forgemind-tmp/world-integration/player-preview.package");
  FString Package = TEXT("regional-airport-navigation");
  if (!Trainer && FPaths::FileExists(PackageMarker))
  {
    if (!FFileHelper::LoadFileToString(Package, *PackageMarker))
    {
      UE_LOG(LogTemp, Error, TEXT("Could not read the regional preview package marker"));
      return nullptr;
    }
    Package.TrimStartAndEndInline();
    if (Package.IsEmpty() || Package == TEXT(".") || Package == TEXT("..") || FPaths::GetCleanFilename(Package) != Package
      || FPaths::IsDrive(Package))
    {
      UE_LOG(LogTemp, Error, TEXT("Invalid regional preview package directory"));
      return nullptr;
    }
  }
  if (!UFlyingInstalledPackageLibrary::SelectInstalledPackage(
    DataRoot, Package, Assets->ManifestSha256, Diagnostic))
  {
    UE_LOG(LogTemp, Error, TEXT("Regional preview package selection failed: %s"), *Diagnostic);
    return nullptr;
  }

  if (ACesiumGeoreference* Georeference = ACesiumGeoreference::GetDefaultGeoreference(&World))
  {
    Georeference->SetOriginLongitudeLatitudeHeight(Assets->OriginLongitudeLatitudeHeight);
  }
  AFlyingRegionalWorld* Region = nullptr;
  for (TActorIterator<AFlyingRegionalWorld> It(&World); It; ++It)
  {
    Region = *It;
    break;
  }
  if (!Region)
  {
    Region = World.SpawnActor<AFlyingRegionalWorld>();
  }
  if (!Region)
  {
    UE_LOG(LogTemp, Error, TEXT("Regional preview could not spawn the regional world"));
    return nullptr;
  }

  Region->bTrainerScene = Trainer.IsValid();
  Region->Assets = Assets;
  if (!Region->SynchronizeSelectedPackage())
  {
    UE_LOG(LogTemp, Error, TEXT("Regional preview terrain binding failed: %s"), *Region->Diagnostic);
    return nullptr;
  }
  if (Trainer)
    return StartTrainer(World,Trainer,Region);
  const TWeakObjectPtr<UStaticMesh> PreviewTerrain(Terrain);
  World.GetTimerManager().SetTimerForNextTick(FTimerDelegate::CreateWeakLambda(Region, [Region, PreviewTerrain]
  {
    if (const UStaticMesh* Mesh = PreviewTerrain.Get())
    {
      FrameRegionalPreview(*Region->GetWorld(), *Region, *Mesh);
    }
  }));
  return nullptr;
}
}

AFlyingCoreSimAircraftActor* FRegionalFlight::Launch(UWorld& World, const TSharedPtr<FRegionalFlight>& Trainer)
{
  if (!Trainer || !Trainer->bFromMenu || Trainer->SceneFolder.IsEmpty()) return nullptr;
  const auto& Selection = flying::core_sim::selected_package_runtime().current();
  auto* Geo = ACesiumGeoreference::GetDefaultGeoreference(&World);
  if (!Geo || (Selection.package_location / "flight") != std::filesystem::weakly_canonical(*Trainer->SceneFolder))
    return nullptr;
  const FVector Origin(Selection.origin_longitude_deg, Selection.origin_latitude_deg, Selection.origin_height_m);
  Geo->SetOriginLongitudeLatitudeHeight(Origin);
  AFlyingRegionalWorld* Region = nullptr;
  for (TActorIterator<AFlyingRegionalWorld> It(&World); It; ++It)
  {
    Region = *It;
    break;
  }
  if (!Region) Region = World.SpawnActor<AFlyingRegionalWorld>();
  if (!Region) return nullptr;

  Region->bTrainerScene = Region->bCatalogScene = true;
  auto* Art = NewObject<UFlyingRegionalWorldAssets>(Region);
  Region->Assets = Art;
  Art->ManifestSha256 = Trainer->SceneIdentity;
  Art->OriginLongitudeLatitudeHeight = Origin;
  auto Mesh = [](const TCHAR* Kind) {
    return LoadObject<UStaticMesh>(nullptr,*FString::Printf(
        TEXT("/Game/Flying/FlightLibrary/SM_LKCTRE_%s.SM_LKCTRE_%s"),Kind,Kind));
  };
  Art->GrassMesh = Mesh(TEXT("Grass"));
  Art->VegetationMesh = Mesh(TEXT("Tree"));
  for (const TCHAR* Kind : {TEXT("Maize"),TEXT("Rapeseed"),TEXT("Wheat")})
  {
    auto& Batch = Art->CropBatches.AddDefaulted_GetRef();
    Batch.Species = FName(Kind);
    Batch.Mesh = Mesh(Kind);
  }
  if (!Region->SynchronizeSelectedPackage()) return nullptr;
  UE_LOG(LogTemp, Display, TEXT("Catalog scene %s: %.6f N %.6f E  %.1f m, %s"),
         *Trainer->Departure,Origin.Y,Origin.X,Origin.Z,*Trainer->SceneIdentity);
  return StartTrainer(World,Trainer,Region);
}
#endif

void AFlyingPilotGameMode::BeginPlay()
{
  Super::BeginPlay();

#if WITH_EDITOR
  if (UWorld* World = GetWorld(); World && (FRegionalFlight::Requested() ||
      (World->WorldType == EWorldType::PIE && !FParse::Param(FCommandLine::Get(), TEXT("FlightMenu")) &&
       FPaths::FileExists(FPaths::ProjectDir() / TEXT("../.forgemind-tmp/world-integration/player-preview.enabled")))))
  {
    StartRegionalPreview(*World, FRegionalFlight::Requested() ? MakeShared<FRegionalFlight>() : TSharedPtr<FRegionalFlight>{});
    return;
  }
#endif

  const UFlyingPresentationSettings* Settings = GetDefault<UFlyingPresentationSettings>();
  if (!Settings->bSpawnDefaultSceneOnBeginPlay || !GetWorld())
  {
    return;
  }

  if (!IsRunningCommandlet() && !IsRunningDedicatedServer() &&
      !FParse::Param(FCommandLine::Get(), TEXT("SkipFlightMenu")) &&
      GetWorld()->SpawnActor<AFlyingLocationMenu>())
  {
    return;
  }

  ACesiumGeoreference* Georeference = ACesiumGeoreference::GetDefaultGeoreference(this);
  try
  {
    const auto& Selected = flying::core_sim::selected_package_runtime().current();
    if (Georeference) Georeference->SetOriginLongitudeLatitudeHeight(FVector(
      Selected.origin_longitude_deg, Selected.origin_latitude_deg, Selected.origin_height_m));
  }
  catch (const std::exception&) {}

  bool bHasTerrainActor = false;
  for (TActorIterator<AFlyingRegionalWorld> It(GetWorld()); It; ++It)
  {
    bHasTerrainActor = true;
    break;
  }

  if (!bHasTerrainActor)
  {
    GetWorld()->SpawnActor<AFlyingRegionalWorld>();
  }

  bool bHasAircraftActor = false;
  for (TActorIterator<AFlyingCoreSimAircraftActor> It(GetWorld()); It; ++It)
  {
    bHasAircraftActor = true;
    break;
  }

  if (!bHasAircraftActor)
  {
    GetWorld()->SpawnActor<AFlyingCoreSimAircraftActor>();
  }
}
