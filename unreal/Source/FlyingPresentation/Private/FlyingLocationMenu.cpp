#include "FlyingLocationMenu.h"
#include "FlyingFlightHUD.h"
#include "RegionalFlight.h"
#include "Kismet/GameplayStatics.h"
#include "SFlyingLocationBrowser.h"
#include "Async/Async.h"
#include "CesiumGeoreference.h"
#include "Engine/Engine.h"
#include "Engine/GameViewportClient.h"
#include "Engine/World.h"
#include "FlyingCoreSimAircraftActor.h"
#include "FlyingCoreSimComponent.h"
#include "FlyingInstalledPackageLibrary.h"
#include "GameFramework/PlayerController.h"
#include "Materials/MaterialInterface.h"
#include "ProceduralMeshComponent.h"
#include "UObject/ConstructorHelpers.h"
#include "Widgets/Layout/SBorder.h"
#include "Widgets/Text/STextBlock.h"
#include "flying/geo_terrain/geodesy.hpp"

using namespace flying::locations;

namespace
{
struct FLoadResult
{
  std::shared_ptr<Catalog> Data;
  FString Status;
};
double SceneDepth(const TArray<FVector2D>& Boundary, const FVector& PositionCm)
{
  if (Boundary.Num() != 4) return -1.;
  const FVector2D Local(PositionCm.X*.01, PositionCm.Y*.01);
  double Inside = 1.e9;
  for (int Edge=0; Edge<4; ++Edge)
  {
    const FVector2D Direction = Boundary[(Edge+1)%4] - Boundary[Edge];
    Inside = FMath::Min(Inside,FVector2D::CrossProduct(Direction.GetSafeNormal(),Local-Boundary[Edge]));
  }
  return Inside;
}

struct FCellMesh
{
  TArray<FVector> Vertices, Normals;
  TArray<FColor> Colors;
  TArray<int32> Indices;
  FString Error;
};

FLoadResult ReadLocations(const FString& Index, const FString& Root)
{
  try
  {
    auto Data = std::make_shared<Catalog>(Catalog::load(*Index, *Root));
    UE_LOG(LogTemp, Display, TEXT("Location menu: %d airports, %d installed cells"), int32(Data->locations.size()),
           int32(Data->installed.size()));
    return {Data, TEXT("Kolečko myši přiblíží mapu. Tažením ji posunete.     •     Terén a ortofoto © ČÚZK")};
  }
  catch (const std::exception& Error)
  {
    UE_LOG(LogTemp, Warning, TEXT("Cannot load %s: %s"), *Index, UTF8_TO_TCHAR(Error.what()));
    return {nullptr, TEXT("Katalog nelze načíst. Zkontrolujte soubor ") + Index};
  }
}

#if WITH_EDITOR
void PrepareFlight(const Catalog& Data, const std::string& Code, Transfer& Progress)
{
  const FString Project = FPaths::ConvertRelativePathToFull(FPaths::ProjectDir() / TEXT(".."));
  FString Python = FPlatformMisc::GetEnvironmentVariable(TEXT("FLYING_SCENERY_PYTHON"));
  if (Python.IsEmpty())
  {
    Python = Project / TEXT(".forgemind-tmp/scenery-venv/Scripts/python.exe");
    if (!FPaths::FileExists(Python)) Python = Project / TEXT(".forgemind-tmp/lkctre-venv/Scripts/python.exe");
  }
  const FString Script = Project / TEXT("Tools/WorldIntegration/prepare_location.py");
  if (!FPaths::FileExists(Python) || !FPaths::FileExists(Script))
    throw std::runtime_error("Missing scenery generator. Check FLYING_SCENERY_PYTHON.");
  const FString Index(Data.indexPath.c_str());
  const FString State = Index + TEXT(".progress");
  IFileManager::Get().Delete(*State, false, true);
  const FString Args = FString::Printf(TEXT("-u -X utf8 \"%s\" %s --index \"%s\""), *Script, UTF8_TO_TCHAR(Code.c_str()), *Index);
  Progress.preparing = true;
  auto Process = FPlatformProcess::CreateProc(*Python, *Args, false, true, true, nullptr, 0, *Project, nullptr);
  if (!Process.IsValid()) throw std::runtime_error("Cannot launch scenery generator.");
  while (FPlatformProcess::IsProcRunning(Process))
  {
    if (Progress.cancel)
    {
      FPlatformProcess::TerminateProc(Process, true);
      break;
    }
    FPlatformProcess::Sleep(.2f);
  }
  FPlatformProcess::WaitForProc(Process);
  int32 Result = -1;
  FPlatformProcess::GetProcReturnCode(Process, &Result);
  FPlatformProcess::CloseProc(Process);
  if (Result || Progress.cancel)
  {
    FString Diagnostic;
    FFileHelper::LoadFileToString(Diagnostic,*State);
    throw std::runtime_error(TCHAR_TO_UTF8(*Diagnostic.Left(240)));
  }
}
#endif

FLoadResult InstallLocations(std::shared_ptr<const Catalog> Data, Plan Request, std::shared_ptr<Transfer> Progress)
{
  auto Next = std::make_shared<Catalog>(*Data);
  FString Status = TEXT("Lokalita je připravená k letu offline.");
  bool bInstalled = false;
  try
  {
#if WITH_EDITOR
    if (!Request.prepare.empty())
    {
      const auto Code = Request.prepare;
      PrepareFlight(*Data,Code,*Progress);
      Next = std::make_shared<Catalog>(Catalog::load(Data->indexPath,Data->root));
      const auto Found = std::find_if(Next->locations.begin(),Next->locations.end(),
          [&](const Location& Item) { return Item.id == Code; });
      if (Found == Next->locations.end() || Found->scene.empty()) throw std::runtime_error("Missing generated scene");
      Request = Next->plan(*Found);
      Data = Next;
    }
#endif
    Data->install(Request, *Progress);
    bInstalled = true;
  }
  catch (const std::exception& Error)
  {
    Status = Progress->cancel ? TEXT("Stahování pozastaveno. Pokračujte tlačítkem pro stažení.")
                              : TEXT("Instalace se nezdařila. Zkuste ji zopakovat. ");
    if (!Progress->cancel)
      Status += UTF8_TO_TCHAR(Error.what());
  }
  try
  {
    Next->scan();
    if (bInstalled)
    {
      for (const auto& Item : Next->locations)
        if (Request.packages.contains(Item.package) && Item.starts.empty())
          Status = TEXT("Lokalitu nelze spustit. Zkontrolujte data a zopakujte instalaci.");
    }
    UE_LOG(LogTemp, Display, TEXT("Location installation: %s (%d cells)"), *Status, int32(Next->installed.size()));
    return {Next, Status};
  }
  catch (const std::exception& Error)
  {
    return {nullptr, UTF8_TO_TCHAR(Error.what())};
  }
}

double InitialBearing(const flying::core_sim::PilotScenarioLocation& Point, Position Target)
{
  const double DeltaLon = FMath::DegreesToRadians(Target.lon - Point.longitude_deg);
  const double Lat = FMath::DegreesToRadians(Point.latitude_deg);
  const double TargetLat = FMath::DegreesToRadians(Target.lat);
  const double East = FMath::Sin(DeltaLon) * FMath::Cos(TargetLat);
  const double North =
      FMath::Cos(Lat) * FMath::Sin(TargetLat) - FMath::Sin(Lat) * FMath::Cos(TargetLat) * FMath::Cos(DeltaLon);
  return FRotator::ClampAxis(FMath::RadiansToDegrees(FMath::Atan2(East, North)));
}

FCellMesh MakeTile(const Catalog& Data, Cell Key, FMatrix EcefToWorld, const TArray<FVector2D>& Boundary)
{
  FCellMesh Mesh;
  try
  {
    const auto Samples = Data.read_tile(Key);
    constexpr int32 Side = intervals + 1;
    TArray<bool> Hidden;
    Hidden.Reserve(Side*Side);
    Mesh.Vertices.Reserve(Side * Side);
    Mesh.Colors.Reserve(Side * Side);
    Mesh.Indices.Reserve(intervals * intervals * 6);
    Mesh.Normals.Reserve(Side * Side);
    for (int32 Row = 0; Row < Side; ++Row)
    {
      for (int32 Col = 0; Col < Side; ++Col)
      {
        const int32 Index = Row * Side + Col;
        const auto& Vertex = Samples[Index];
        const double Lat = double(Key.second * intervals + Row) / (rows * intervals);
        const double Lon = double(Key.first * intervals + Col) / (columns * intervals);
        using namespace flying::geo_terrain;
        const auto Position =
            geodetic_to_ecef(make_geodetic_degrees(Lat, Lon, EllipsoidalHeight{Vertex.height})).meters;
        FVector VertexCm(EcefToWorld.TransformPosition(FVector(Position.x, Position.y, Position.z)));
        // Fade the lower resolution grid under the actual rotated outline. The inner
        // area has no duplicate faces and the short overlap hides T-junctions.
        const double Inside = SceneDepth(Boundary, VertexCm);
        if (!Boundary.IsEmpty())
          VertexCm.Z -= FMath::Clamp((Inside+10.)/26.,0.,1.) * 900.;
        Hidden.Add(Inside > 12.);
        Mesh.Vertices.Add(VertexCm);
        const FColor Srgb(Vertex.red, Vertex.green, Vertex.blue, 255);
        Mesh.Colors.Add(Boundary.IsEmpty() ? Srgb : FLinearColor::FromSRGBColor(Srgb).ToFColor(false));
        if (Row < intervals && Col < intervals && !Hidden[Index])
          Mesh.Indices.Append({Index, Index + 1, Index + Side, Index + 1, Index + Side + 1, Index + Side});
      }
    }
    for (int32 I = 0; I < Side * Side; ++I)
    {
      const auto& V = Mesh.Vertices;
      const FVector East = V[I + (I % Side < intervals)] - V[I - (I % Side > 0)];
      const FVector North = V[I + (I / Side < intervals ? Side : 0)] - V[I - (I >= Side ? Side : 0)];
      Mesh.Normals.Add(FVector::CrossProduct(North, East).GetSafeNormal());
    }
  }
  catch (const std::exception& Error)
  {
    Mesh.Error = UTF8_TO_TCHAR(Error.what());
  }
  return Mesh;
}
} // namespace

struct FLocationSession
{
  std::shared_ptr<const Catalog> Data;
  std::shared_ptr<Transfer> Progress;
  uint64 Bytes = 0;
  double NextStatus = 0;
  TFuture<FLoadResult> Loading;
  std::map<Cell, TFuture<FCellMesh>> Pending;
  std::map<Cell, UProceduralMeshComponent*> Loaded;
  TSharedPtr<FRegionalFlight> Trainer;
  bool bReady = false;
  FString ReturnMessage;
  TSharedPtr<SWidget> BoundaryNotice;
};

AFlyingLocationMenu::AFlyingLocationMenu()
{
  PrimaryActorTick.bCanEverTick = true;
  PrimaryActorTick.TickGroup = TG_PostUpdateWork;
  RootComponent = CreateDefaultSubobject<USceneComponent>(TEXT("FlightTiles"));
  static ConstructorHelpers::FObjectFinder<UMaterialInterface> Material(
      TEXT("/Game/Flying/Materials/M_OfflineVertexColor.M_OfflineVertexColor"));
  TerrainMaterial = Material.Object;
}

void AFlyingLocationMenu::Open()
{
  auto* Player = GetWorld()->GetFirstPlayerController();
  if (!Player || !GetWorld()->GetGameViewport())
    return;
  if (!Session)
    Session = MakeShared<FLocationSession>();
  SAssignNew(Browser, SFlyingLocationBrowser)
      .OnLaunch_UObject(this, &AFlyingLocationMenu::StartFlight)
      .OnPause_Lambda(
          [State = Session]
          {
            if (State->Progress)
              State->Progress->cancel = true;
          })
      .OnPrepare_Lambda(
          [State = Session](Plan Request)
          {
            if (State->Loading.IsValid())
              return;
            State->Progress = std::make_shared<Transfer>();
            State->Bytes = Request.bytes;
            State->Loading = Async(EAsyncExecution::ThreadPool,
                                   [Data = State->Data, Request = MoveTemp(Request), Progress = State->Progress]
                                   { return InstallLocations(Data, Request, Progress); });
          });
  GetWorld()->GetGameViewport()->AddViewportWidgetContent(Browser.ToSharedRef(), 100);
  Player->bShowMouseCursor = true;
  Player->SetInputMode(FInputModeUIOnly().SetLockMouseToViewportBehavior(EMouseLockMode::DoNotLock));
  FString Index = FPaths::ProjectConfigDir() / TEXT("Locations/catalog.json");
#if !UE_BUILD_SHIPPING
  if (!FPaths::FileExists(Index))
    Index = FPaths::ProjectSavedDir() / TEXT("Flying/Locations/flight.json");
  FParse::Value(FCommandLine::Get(), TEXT("FlightCatalog="), Index);
#endif
#if WITH_EDITOR
  if (!FPaths::FileExists(Index) && !FParse::Value(FCommandLine::Get(),TEXT("FlightCatalog="),Index))
  {
    IFileManager::Get().MakeDirectory(*FPaths::GetPath(Index),true);
    IFileManager::Get().Copy(*Index,*(FPaths::ProjectDir() / TEXT("../Tools/WorldIntegration/location_catalog.json")),false);
  }
#endif
  Index = FPaths::ConvertRelativePathToFull(Index);
  FString Root = FPlatformMisc::GetEnvironmentVariable(TEXT("FLYING_DATA_ROOT"));
  if (Root.IsEmpty())
    Root = FPaths::ProjectSavedDir() / TEXT("Flying");
  Root = FPaths::ConvertRelativePathToFull(Root / TEXT("Locations/installed"));
  Session->Loading = Async(EAsyncExecution::ThreadPool, [Index, Root] { return ReadLocations(Index, Root); });
}

void AFlyingLocationMenu::Close()
{
  if (Browser && GetWorld()->GetGameViewport())
    GetWorld()->GetGameViewport()->RemoveViewportWidgetContent(Browser.ToSharedRef());
  Browser.Reset();
  if (Session && Session->BoundaryNotice && GetWorld()->GetGameViewport())
  {
    GetWorld()->GetGameViewport()->RemoveViewportWidgetContent(Session->BoundaryNotice.ToSharedRef());
    Session->BoundaryNotice.Reset();
  }
}

void AFlyingLocationMenu::Tick(float DeltaSeconds)
{
  Super::Tick(DeltaSeconds);
  if (Aircraft)
  {
    auto* Player = GetWorld()->GetFirstPlayerController();
    if ((Player && Player->WasInputKeyJustPressed(EKeys::M)) || (Session->Trainer && !Session->Trainer->Ready()))
      ReturnToMenu();
    else
      Stream();
    return;
  }
  if (!Browser)
    Open();
  if (!Browser || !Session->Loading.IsValid())
    return;
  if (Session->Loading.IsReady())
  {
    auto Result = Session->Loading.Get();
    Session->Loading.Reset();
    Session->Progress.reset();
    Session->Data = Result.Data;
    Browser->Refresh(Session->Data, Session->ReturnMessage.IsEmpty() ? Result.Status : Session->ReturnMessage);
    Session->ReturnMessage.Reset();
  }
  else if (Session->Progress)
  {
    if (Session->Progress->preparing)
    {
      FString Status;
      if (Session->NextStatus <= FPlatformTime::Seconds())
      {
        Session->NextStatus = FPlatformTime::Seconds() + 1.;
        if (!FFileHelper::LoadFileToString(Status,*(FString(Session->Data->indexPath.c_str())+TEXT(".progress"))))
          Status = TEXT("Připravuji zdroje letiště…");
        Browser->Status(Status.Left(240),true);
      }
      return;
    }
    const double Fraction = double(Session->Progress->completed.load()) / FMath::Max<uint64>(Session->Bytes, 1);
    Browser->Status(FString::Printf(TEXT("Stahuji a ověřuji data   ·   %.0f %%"), Fraction * 100), true);
  }
}

void AFlyingLocationMenu::StartFlight(int32 Airport, int32 Start, int32 Mode, int32 Destination)
{
  if (Session->Loading.IsValid() || !Session->Data || !Browser)
    return;
  const auto Data = Session->Data;
  const auto& Item = Data->locations.at(Airport);
  const auto& Point = Item.starts.at(Start);
  const auto* TargetAirport = Destination >= 0 ? &Data->locations.at(Destination) : nullptr;
  const auto Coverage = Data->plan(Item, TargetAirport, Position{Point.longitude_deg, Point.latitude_deg});
  const bool bTrainingStrip = Mode == LocationMode::Strip || Mode == LocationMode::Cold;
  if (Coverage.gap || Coverage.bytes || (TargetAirport && TargetAirport->starts.empty()) ||
      ((bTrainingStrip || Item.detailed) && !CanUseTrainer(Item)))
  {
    Browser->Status(TEXT("Start nebo trasa nejsou dostupné. Zkontrolujte data lokality."), false);
    return;
  }
  FString Reason;
  auto* Geo = ACesiumGeoreference::GetDefaultGeoreference(this);
  auto* Player = GetWorld()->GetFirstPlayerController();
  if (!Geo || !TerrainMaterial || !Player)
  {
    Browser->Status(TEXT("Chybí georeference, materiál nebo ovladač hráče."), false);
    return;
  }
  auto& Runtime = flying::core_sim::selected_package_runtime();
  if (!UFlyingInstalledPackageLibrary::SelectInstalledPackage(
          Data->root.c_str(), UTF8_TO_TCHAR(Item.package.c_str()), UTF8_TO_TCHAR(Item.package.c_str()), Reason))
  {
    Browser->Status(Reason, false);
    return;
  }
  Runtime.set_terrain_elevation_provider(
      [Data, Hash = Item.package](const auto& Config, double Lat, double Lon) -> std::optional<double>
      {
        if (Config.manifest_sha256 != Hash)
          return {};
        return Data->elevation({Lon, Lat});
      });
  FFlyingScenarioSelection Selection;
  Selection.LocationId = FName(UTF8_TO_TCHAR(Point.location_id.c_str()));
  // A simulator strip is an explicit opt-in to a separate, manifest-bound contact mesh.
  // Never claim a verified catalog runway or promote an airborne-only package.
  Selection.StartMode = bTrainingStrip ? EFlyingScenarioStartMode::Airborne : static_cast<EFlyingScenarioStartMode>(Mode);
  if (!UFlyingInstalledPackageLibrary::BindSelection(Selection, Reason))
  {
    Browser->Status(Reason, false);
    return;
  }
#if WITH_EDITOR
  if (CanUseTrainer(Item) && (bTrainingStrip || Selection.StartMode == EFlyingScenarioStartMode::Airborne))
  {
    auto Trainer = MakeShared<FRegionalFlight>();
    Trainer->bFromMenu = true;
    Trainer->Departure = UTF8_TO_TCHAR(Item.id.c_str());
    Trainer->SceneFolder = (Data->root / Item.package / "flight").c_str();
    Trainer->SceneIdentity = UTF8_TO_TCHAR(Item.scene.c_str());
    Trainer->RunwayLength = Item.length;
    Trainer->RunwayHeading = Point.true_heading_deg;
    const auto Strip = Item.runways.substr(0,Item.runways.find(','));
    Trainer->Runway = UTF8_TO_TCHAR(Strip.c_str());
    Trainer->bColdStart = Mode == LocationMode::Cold;
    auto& Route = Trainer->Route;
    Route.airborne = !bTrainingStrip;
    Route.latitude = Point.latitude_deg;
    Route.longitude = Point.longitude_deg;
    Route.altitude = Point.elevation_m + 450.;
    Route.heading = Point.true_heading_deg;
    if (TargetAirport)
    {
      Trainer->Destination = UTF8_TO_TCHAR(TargetAirport->id.c_str());
      Trainer->TargetLonLat = {TargetAirport->point.lon, TargetAirport->point.lat};
      Route.heading = InitialBearing(Point, TargetAirport->point);
    }
    // Both JSBSim and the rendered world use the same local ESU frame. Evaluate the
    // catalog triangle in geodetic coordinates only when the detailed mesh ends.
    Trainer->CatalogHeight = [Data, Reference=TWeakObjectPtr<ACesiumGeoreference>(Geo),
                              Cache=Catalog::HeightCache{}](double X, double Y, double& Z) mutable
    {
      try
      {
        if (!Reference.IsValid()) return false;
        FVector LLH = Reference->TransformUnrealPositionToLongitudeLatitudeHeight(FVector(X*100,Y*100,0));
        auto Height = Data->elevation({LLH.X, LLH.Y}, &Cache);
        if (!Height) return false;
        LLH.Z = *Height;
        Z = Reference->TransformLongitudeLatitudeHeightPositionToUnreal(LLH).Z * .01;
        return FMath::IsFinite(Z);
      }
      catch (const std::exception&) { return false; }
    };
    Browser->SetEnabled(false);
    Session->Trainer = Trainer;
    Aircraft = FRegionalFlight::Launch(*GetWorld(), Trainer);
    if (!Aircraft)
    {
      UE_LOG(LogTemp, Error, TEXT("Location trainer failed to load. Rebuild the local flight assets."));
      ReturnToMenu();
      return;
    }
    auto* Simulation = Aircraft->FindComponentByClass<UFlyingCoreSimComponent>();
    Simulation->bAutoAdvance = false;
    if (auto* HUD = Cast<AFlyingFlightHUD>(Player->GetHUD())) HUD->LoadCatalogMap(*Data,*Geo);
    Session->bReady = false;
    Browser->Status(TEXT("Načítám krajinu a letadlo…"), false);
    return;
  }
#endif
  Aircraft = GetWorld()->SpawnActorDeferred<AFlyingCoreSimAircraftActor>(
      AFlyingCoreSimAircraftActor::StaticClass(), FTransform::Identity, nullptr, nullptr,
      ESpawnActorCollisionHandlingMethod::AlwaysSpawn);
  if (!Aircraft)
  {
    Browser->Status(TEXT("Letadlo nelze vytvořit."), false);
    return;
  }
  auto* Sim = Aircraft->FindComponentByClass<UFlyingCoreSimComponent>();
  Sim->bAutoAdvance = false;
  Sim->InitialScenario = Selection;
  Sim->bUseScenarioSelectionOnBeginPlay = true;
  Aircraft->FinishSpawning(FTransform::Identity);
  if (Sim->GetCurrentSnapshot().bValid && Destination >= 0 &&
      Selection.StartMode == EFlyingScenarioStartMode::Airborne)
  {
    const auto& Target = Data->locations.at(Destination).point;
    const double Bearing = InitialBearing(Point, Target);
    Sim->StartScenarioAtPosition(Point.latitude_deg, Point.longitude_deg, Point.elevation_m + 450., Bearing,
                                 Selection.StartMode);
  }
  if (!Sim->GetCurrentSnapshot().bValid)
  {
    Browser->Status(Sim->LastTelemetryStatus, false);
    Aircraft->Destroy();
    Aircraft = nullptr;
    return;
  }
  Geo->SetOriginLongitudeLatitudeHeight(FVector(Point.longitude_deg, Point.latitude_deg, Point.elevation_m));
  Aircraft->UpdatePresentationFromCoreSim();
  Aircraft->SetCockpitCameraMode(EFlyingCockpitCameraMode::ExteriorOrbit);
  Player->bAutoManageActiveCameraTarget = false;
  if (APawn* Pawn = Player->GetPawn())
  {
    Pawn->SetActorHiddenInGame(true);
    Pawn->DisableInput(Player);
    Pawn->SetActorEnableCollision(false);
  }
  Player->SetViewTarget(Aircraft);
  Session->bReady = false;
  Browser->Status(TEXT("Načítám terén v okolí startu…"), false);
  Browser->SetEnabled(false);
  UE_LOG(LogTemp, Display, TEXT("Preparing location flight %s"), *Selection.LocationId.ToString());
}

void AFlyingLocationMenu::Stream()
{
  auto* Sim = Aircraft->FindComponentByClass<UFlyingCoreSimComponent>();
  const auto& Snapshot = Sim->GetCurrentSnapshot();
  auto* Geo = ACesiumGeoreference::GetDefaultGeoreference(this);
  if (Session->Trainer && !Snapshot.bValid && Session->Trainer->Ready()) return;
  if (!Geo || !Snapshot.bValid)
  {
    ReturnToMenu();
    return;
  }
  const auto At = [&](double Seconds)
  {
    const FVector P = Geo->TransformUnrealPositionToLongitudeLatitudeHeight(
        Geo->TransformEarthCenteredEarthFixedPositionToUnreal(Snapshot.EcefPositionMeters +
                                                              Snapshot.EcefVelocityMetersPerSecond * Seconds));
    return Position{P.X, P.Y};
  };
  const Position Here = At(0);
  const auto Key = Here.cell();
  const auto& Data = *Session->Data;
  auto InScene = [&](double Seconds)
  {
    return Session->Trainer && SceneDepth(Session->Trainer->Boundary,
        Geo->TransformEarthCenteredEarthFixedPositionToUnreal(Snapshot.EcefPositionMeters +
           Snapshot.EcefVelocityMetersPerSecond * Seconds)) >= 0;
  };
  if (!Data.installed.contains(Key) && !InScene(0))
  {
    Session->ReturnMessage = TEXT("Let dosáhl hranice nainstalovaného terénu.");
    ReturnToMenu();
    return;
  }
  if (Session->BoundaryNotice)
    Session->BoundaryNotice->SetVisibility((InScene(45) || Data.covered(Here, At(45))) ? EVisibility::Collapsed
                                                                      : EVisibility::HitTestInvisible);

  const auto Ahead = At(25).cell();
  const auto Distance = [](Cell A, Cell B)
  { return FMath::Max(FMath::Abs(A.first - B.first), FMath::Abs(A.second - B.second)); };
  auto& Loaded = Session->Loaded;
  auto& Pending = Session->Pending;
  for (auto It = Loaded.begin(); It != Loaded.end();)
  {
    if (Distance(It->first, Key) > 7 && Distance(It->first, Ahead) > 7)
    {
      if (It->second) It->second->DestroyComponent();
      It = Loaded.erase(It);
    }
    else
      ++It;
  }
  // Limit component registration to one cell per frame, even after an I/O burst.
  for (auto It = Pending.begin(); It != Pending.end(); ++It)
  {
    if (!It->second.IsReady())
      continue;
    FCellMesh Mesh = It->second.Get();
    const Cell Ready = It->first;
    Pending.erase(It);
    if (!Mesh.Error.IsEmpty())
    {
      Session->ReturnMessage = Mesh.Error;
      ReturnToMenu();
      return;
    }
    if (Mesh.Indices.IsEmpty())
    {
      Loaded.emplace(Ready,nullptr);
      break;
    }
    auto* Part = NewObject<UProceduralMeshComponent>(this);
    Part->SetupAttachment(RootComponent);
    Part->SetCollisionEnabled(ECollisionEnabled::NoCollision);
    Part->SetCanEverAffectNavigation(false);
    Part->SetCastShadow(false);
    Part->SetMaterial(0, TerrainMaterial);
    Part->CreateMeshSection(0, Mesh.Vertices, Mesh.Indices, Mesh.Normals, {}, Mesh.Colors, {}, false);
    Part->RegisterComponent();
    Loaded.emplace(Ready, Part);
    break;
  }
  bool NearReady = true;
  const auto Transform = Geo->ComputeEarthCenteredEarthFixedToUnrealTransformation();
  for (int32 Radius = 0; Radius <= 5; ++Radius)
  {
    for (const Cell Center : {Key, Ahead})
    {
      for (int32 Y = -Radius; Y <= Radius; ++Y)
        for (int32 X = -Radius; X <= Radius; ++X)
        {
          if (FMath::Max(FMath::Abs(X), FMath::Abs(Y)) != Radius)
            continue;
          const Cell Next{Center.first + X, Center.second + Y};
          if (!Data.installed.contains(Next) || Loaded.contains(Next))
            continue;
          if (Distance(Next, Key) <= 1)
            NearReady = false;
          if (Pending.size() >= 4 || Pending.contains(Next))
            continue;
          Pending.emplace(Next, Async(EAsyncExecution::ThreadPool, [Catalog = Session->Data, Next, Transform, Boundary = Session->Trainer ? Session->Trainer->Boundary : TArray<FVector2D>{}]
                                      { return MakeTile(*Catalog, Next, Transform, Boundary); }));
        }
    }
  }
  if (!Session->bReady && NearReady)
  {
    Session->bReady = true;
    Close();
    auto* Player = GetWorld()->GetFirstPlayerController();
    Session->BoundaryNotice =
        SNew(SBorder)
            .BorderImage(FCoreStyle::Get().GetBrush("NoBrush"))
            .HAlign(HAlign_Center)
            .VAlign(VAlign_Top)
            .Padding(30)
            .Visibility(EVisibility::Collapsed)[SNew(STextBlock)
                                                    .Text(FText::FromString(TEXT(
                                                        "Blížíte se k hranici stažené oblasti.    M  ·  Menu")))
                                                    .Font(FCoreStyle::GetDefaultFontStyle("Bold", 14))
                                                    .ColorAndOpacity(FLinearColor(1.f, .72f, .28f))
                                                    .ShadowOffset(FVector2D(1, 1))];
    GetWorld()->GetGameViewport()->AddViewportWidgetContent(Session->BoundaryNotice.ToSharedRef(), 80);
    Player->bShowMouseCursor = false;
    Player->SetInputMode(FInputModeGameOnly());
    Sim->bAutoAdvance = true;
    UE_LOG(LogTemp, Display, TEXT("Location flight ready; %d loaded terrain cells"), int32(Loaded.size()));
  }
}

void AFlyingLocationMenu::ReturnToMenu()
{
  if (Session->Trainer)
  {
    UE_LOG(LogTemp, Display, TEXT("Returning from trainer to location selection"));
    // Reload the startup map to release the trainer's modified sky, lighting, HUD,
    // input and resident meshes before starting another flight.
    Session->Trainer.Reset();
    SetActorTickEnabled(false);
    UGameplayStatics::OpenLevel(this, FName(*UGameplayStatics::GetCurrentLevelName(this)), true);
    return;
  }
  Aircraft->Destroy();
  Aircraft = nullptr;
  auto& Runtime = flying::core_sim::selected_package_runtime();
  Runtime.set_terrain_elevation_provider({});
  Runtime.clear();
  for (const auto& Item : Session->Loaded)
    if (Item.second) Item.second->DestroyComponent();
  Session->Loaded.clear();
  Session->Pending.clear();
  Close();
  Open();
}

void AFlyingLocationMenu::EndPlay(const EEndPlayReason::Type Reason)
{
  if (Session && Session->Progress)
    Session->Progress->cancel = true;
  if (Session && Session->Loading.IsValid())
    Session->Loading.Wait();
  if (Session)
    for (auto& Tile : Session->Pending) Tile.second.Wait();
  Close();
  if (Session)
  {
    auto& Runtime = flying::core_sim::selected_package_runtime();
    Runtime.set_terrain_elevation_provider({});
    Runtime.clear();
  }
  Session.Reset();
  Super::EndPlay(Reason);
}
