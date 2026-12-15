#if WITH_DEV_AUTOMATION_TESTS

#include "FlyingCoreSimAircraftActor.h"
#include "FlyingCoreSimComponent.h"
#include "FlyingLocationMenu.h"
#include "LocationCatalog.h"
#include <fstream>
#include "../../../../core_sim/src/package_io.hpp"
#include "CesiumGeoreference.h"
#include "Engine/Engine.h"
#include "Engine/GameViewportClient.h"
#include "EngineUtils.h"
#include "Misc/AutomationTest.h"
#include "ProceduralMeshComponent.h"
#include "UnrealClient.h"
#include "Widgets/Input/SButton.h"
#include "Widgets/SWindow.h"

IMPLEMENT_SIMPLE_AUTOMATION_TEST(FFlyingLocationBrowserTest, "Flying.Presentation.Locations.OfflineStart",
                                 EAutomationTestFlags::ClientContext | EAutomationTestFlags::ProductFilter)

IMPLEMENT_SIMPLE_AUTOMATION_TEST(FFlyingLocationStorageTest, "Flying.Presentation.Locations.Storage",
                                 EAutomationTestFlags::ClientContext | EAutomationTestFlags::ProductFilter)

bool FFlyingLocationStorageTest::RunTest(const FString& Parameters)
{
  using namespace flying::locations;
  const auto A = Position{100.5 / columns, 100.5 / rows};
  const auto B = Position{103.5 / columns, 100.5 / rows};
  TestTrue(TEXT("All intermediate cells in both directions"),
           route(A, B).size() == 4 && route(A, B) == route(B, A));
  Catalog Missing;
  Missing.installed = {A.cell(), B.cell()};
  TestFalse(TEXT("A gap blocks direct flight"), Missing.covered(A, B));
  Missing.installed.insert({101, 100});
  Missing.installed.insert({102, 100});
  TestTrue(TEXT("Adjacent cells restore coverage"), Missing.covered(A, B));

  FString Index;
  if (!FParse::Value(FCommandLine::Get(), TEXT("FlightCatalog="), Index))
    return true;
  const auto Directory = FPaths::ProjectSavedDir() / TEXT("Automation/Tmp") / FGuid::NewGuid().ToString();
  try
  {
    FString TransferUrl, Reference;
    if (FParse::Value(FCommandLine::Get(), TEXT("LocationTransferUrl="), TransferUrl) &&
        FParse::Value(FCommandLine::Get(), TEXT("LocationReference="), Reference))
    {
      // Only run on explicit request with a known reference payload. Some servers ignore Range.
      const fs::path Target = fs::path(*Directory) / "transfer.part";
      fs::create_directories(Target.parent_path());
      const auto Payload = flying::core_sim::package_io::read_text_file(*Reference);
      const File Expected{flying::core_sim::package_io::sha256_text(Payload), Payload.size()};
      std::ofstream(Target, std::ios::binary).write(Payload.data(), Payload.size()/3);
      Transfer Download;
      download(TCHAR_TO_UTF8(*TransferUrl), Target, Expected, Download);
      TestTrue(TEXT("HTTPS payload matches the reference after resumption or restart"),
               flying::core_sim::package_io::sha256_file(Target) == Expected.hash && Download.completed == Expected.bytes);
      AddInfo(FString::Printf(TEXT("Verified HTTPS transfer of %lld bytes"), static_cast<int64>(Expected.bytes)));
    }
    auto Data = Catalog::load(*Index, *Directory);
    if (!Data.url.empty())
      return true;
    const auto& First = Data.locations.front();
    const auto All = Data.plan(First);
    Plan Partial;
    Partial.cells.insert(*All.cells.begin());
    Transfer Progress;
    Data.install(Partial, Progress);
    Progress.cancel = true;
    try
    {
      Data.install(All, Progress);
      AddError(TEXT("Cancelled install finished"));
    }
    catch (const std::exception&)
    {
    }
    Data.scan();
    TestTrue(TEXT("Partial transfer has no start"), First.starts.empty());
    TestTrue(TEXT("Resume reuses validated tiles"), Data.plan(First).bytes < All.bytes);
    Progress.cancel = false;
    Data.install(Data.plan(First), Progress);
    Data.scan();
    TestFalse(TEXT("Resumed installation has a start"), First.starts.empty());
    const auto& Tile = Data.tiles.at(*All.cells.begin());
    std::ofstream(Data.root / "tiles" / Tile.hash, std::ios::binary) << "damaged";
    Data.scan();
    TestTrue(TEXT("Corrupt terrain blocks starts"), First.starts.empty());
    Data.install(Data.plan(First), Progress);
    Data.scan();
    TestTrue(TEXT("Repair and idempotent install"), Data.plan(First).bytes == 0 && !First.starts.empty());
    if (Data.locations.size() > 1)
    {
      const auto& Next = Data.locations[1];
      const auto Combined = Data.plan(First, &Next);
      auto Expected = Data.plan(Next).bytes;
      for (const auto& CellId : route(First.point, Next.point))
        if (!Data.installed.contains(CellId) && !Data.packages.at(Next.package).cells.contains(CellId) &&
            Data.tiles.contains(CellId))
          Expected += Data.tiles.at(CellId).bytes;
      TestTrue(TEXT("Only missing cells counted"), Combined.bytes == Expected);
    }
  }
  catch (const std::exception& Error)
  {
    AddError(UTF8_TO_TCHAR(Error.what()));
  }
  return !HasAnyErrors();
}

namespace
{
TSharedPtr<SButton> FindButton(TSharedRef<SWidget> Widget, FName Name)
{
  if (!Widget->GetVisibility().IsVisible() || !Widget->IsEnabled())
    return {};
  if (Widget->GetType() == TEXT("SButton") && Widget->GetTag() == Name)
    return StaticCastSharedRef<SButton>(Widget);
  auto* Children = Widget->GetChildren();
  for (int32 I = 0; Children && I < Children->Num(); ++I)
    if (auto Found = FindButton(Children->GetChildAt(I), Name))
      return Found;
  return {};
}

class FCheckLocationStart : public IAutomationLatentCommand
{
  FAutomationTestBase& Test;
  double Deadline = FPlatformTime::Seconds() + 300;
  const bool bCrossing = FParse::Param(FCommandLine::Get(), TEXT("TestLKUO"));
  int32 Stage = 0;
  bool bCaptured = false;

public:
  explicit FCheckLocationStart(FAutomationTestBase& Owner) : Test(Owner) {}
  bool Update() override
  {
    if (FPlatformTime::Seconds() > Deadline)
    {
      Test.AddError(FString::Printf(TEXT("Offline location UI timeout at stage %d"), Stage));
      return true;
    }
    UGameViewportClient* Viewport = GEngine->GameViewport;
    if (!Viewport || !Viewport->GetWindow())
      return false;
    const auto Window = Viewport->GetWindow().ToSharedRef();
    const TCHAR* Steps[] = {TEXT("Stáhnout a připravit"),
                            TEXT("Vybrat start"),
                            TEXT("Přidat cíl"),
                            TEXT("Ústí nad Orlicí\nLKUO  ·  Ke stažení"),
                            TEXT("Stáhnout chybějící data"),
                            TEXT("Zahájit let")};
    if (!bCrossing && Stage == 2)
      Stage = 5;
    if (Stage < 6)
    {
      auto Button = FindButton(Window, Steps[Stage]);
      if (!Button && Stage == 0 && FindButton(Window, Steps[5]))
      {
        Stage = 2;
        return false;
      }
      if (!Button && Stage == 3)
      {
        Button = FindButton(Window, TEXT("Ústí nad Orlicí\nLKUO  ·  Staženo"));
        if (Button) Stage = 4;
      }
      if (!Button)
        return false;
      if (!bCaptured && FParse::Param(FCommandLine::Get(), TEXT("LocationCaptures")))
      {
        FScreenshotRequest::RequestScreenshot(FString::Printf(TEXT("Locations%d.png"), Stage), true, false);
        bCaptured = true;
        return false;
      }
      if (FScreenshotRequest::IsScreenshotRequested())
        return false;
      Test.AddInfo(Steps[Stage]);
      Button->SimulateClick();
      bCaptured = false;
      ++Stage;
      return false;
    }
    auto* World = Viewport->GetWorld();
    TActorIterator<AFlyingLocationMenu> Menu(World);
    TActorIterator<AFlyingCoreSimAircraftActor> Plane(World);
    if (!Menu || !Plane)
      return false;
    auto* Sim = Plane->FindComponentByClass<UFlyingCoreSimComponent>();
    if (!Sim || !Sim->bAutoAdvance || Sim->GetCurrentSnapshot().StepIndex < 20)
      return false;
    TArray<UProceduralMeshComponent*> Meshes;
    Menu->GetComponents(Meshes);
    if (bCrossing && Stage < 8)
    {
      const auto* Geo = ACesiumGeoreference::GetDefaultGeoreference(World);
      const FVector P = Geo->TransformUnrealPositionToLongitudeLatitudeHeight(Plane->GetActorLocation());
      if (Stage == 6)
      {
        Test.TestTrue(TEXT("Departed LKCTRE"), FMath::Abs(P.Y - 49.90944) < .005);
        ++Stage;
      }
      if (P.Y < 49.978 && P.Y > 49.89)
        return false;
      Test.TestTrue(TEXT("Reached LKUO"), FMath::Abs(P.X - 16.42639) < .002 && FMath::Abs(P.Y - 49.97861) < .002);
      Test.AddInfo(FString::Printf(TEXT("LKUO %.5f N %.5f E, %d resident tiles, %.2f seconds"), P.Y, P.X,
                                   Meshes.Num(), Sim->GetCurrentSnapshot().SimulationTimeSeconds));
    }
    if (Stage < 8 && FParse::Param(FCommandLine::Get(), TEXT("LocationCaptures")))
    {
      FScreenshotRequest::RequestScreenshot(TEXT("LocationsFlight.png"), true, false);
      Stage = 8;
      return false;
    }
    if (FScreenshotRequest::IsScreenshotRequested())
      return false;
    Test.TestTrue(TEXT("Surrounding cells loaded"), Meshes.Num() > 1);
    Test.TestTrue(TEXT("Scenario advanced"), Sim->GetCurrentSnapshot().bValid);
    Test.TestTrue(TEXT("Flight is visible"), World->GetFirstPlayerController()->GetViewTarget() == *Plane);
    return true;
  }
};
} // namespace

bool FFlyingLocationBrowserTest::RunTest(const FString& Parameters)
{
  FString Index;
  if (!FParse::Value(FCommandLine::Get(), TEXT("FlightCatalog="), Index) ||
      FPlatformMisc::GetEnvironmentVariable(TEXT("FLYING_DATA_ROOT")).IsEmpty())
  {
    AddInfo(TEXT("Use -FlightCatalog with an isolated FLYING_DATA_ROOT to exercise offline installation."));
    return true;
  }
  ADD_LATENT_AUTOMATION_COMMAND(FCheckLocationStart(*this));
  return true;
}
#endif
