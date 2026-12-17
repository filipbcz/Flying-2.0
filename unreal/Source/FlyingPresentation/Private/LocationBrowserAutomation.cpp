#if WITH_DEV_AUTOMATION_TESTS

#include "FlyingCoreSimAircraftActor.h"
#include "FlyingCoreSimComponent.h"
#include "FlyingLocationMenu.h"
#include "FlyingFlightHUD.h"
#include "FlyingRegionalWorld.h"
#include "FlightLandscape.h"
#include "InputKeyEventArgs.h"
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
    if (First.package.empty())
    {
      TestTrue(TEXT("Provider location requires preparation"), Data.plan(First).prepare == First.id && First.starts.empty());
      return true;
    }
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
    if (!First.scene.empty())
    {
      const auto SceneFile = Data.root / First.package / "flight/night.bin";
      std::ofstream(SceneFile,std::ios::binary) << "damaged";
      Data.scan();
      TestTrue(TEXT("Damaged lighting blocks the whole scene"), First.starts.empty());
      Data.install(Data.plan(First),Progress);
      Data.scan();
      TestFalse(TEXT("Complete scene repair"),First.starts.empty());
    }
    const auto& Tile = Data.tiles.at(*All.cells.begin());
    std::ofstream(Data.root / "tiles" / Tile.hash, std::ios::binary) << "damaged";
    Data.scan();
    TestTrue(TEXT("Corrupt terrain blocks starts"), First.starts.empty());
    Data.install(Data.plan(First), Progress);
    Data.scan();
    TestTrue(TEXT("Repair and idempotent install"), Data.plan(First).bytes == 0 && !First.starts.empty());
    if (Data.locations.size() > 1 && !Data.locations[1].package.empty())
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


class FCheckTrainerSelection : public IAutomationLatentCommand
{
  FAutomationTestBase& Test;
  double Deadline = FPlatformTime::Seconds() + 330.;
  int LastStage = -1;
  int Stage = 0;
  bool Press(APlayerController* PC, FKey Key, EInputEvent Event)
  {
    PC->InputKey(FInputKeyEventArgs(nullptr, FInputDeviceId::CreateFromInternalId(0), Key, Event,
                                  FPlatformTime::Cycles64()));
    ++Stage;
    return false;
  }
public:
  explicit FCheckTrainerSelection(FAutomationTestBase& Owner) : Test(Owner) {}
  bool Update() override
  {
    // Each transition gets a bounded wait. Installing and loading the world
    // are independent of how long it takes to render the airborne leg.
    if (LastStage != Stage)
    {
      LastStage = Stage;
      Deadline = FPlatformTime::Seconds() + 300.;
    }
    if (FPlatformTime::Seconds() > Deadline)
    {
      Test.AddError(FString::Printf(TEXT("Trainer selection timeout at stage %d"), Stage));
      return true;
    }
    UGameViewportClient* Viewport = GEngine->GameViewport;
    if (!Viewport || !Viewport->GetWindow() || !Viewport->GetWorld()) return false;
    auto* World = Viewport->GetWorld();
    auto* PC = World->GetFirstPlayerController();
    if (!PC || FScreenshotRequest::IsScreenshotRequested()) return false;
    auto Click = [&](const TCHAR* Name)
    {
      if (auto Button = FindButton(Viewport->GetWindow().ToSharedRef(), Name))
      {
        Test.AddInfo(Name);
        Button->SimulateClick();
        ++Stage;
      }
      return false;
    };
    switch (Stage)
    {
      case 0: return Click(TEXT("Na dráze  ·  ruční start"));
      case 1: case 7: case 12: return Click(TEXT("Zahájit let"));
      case 6: return Click(TEXT("Ústí nad Orlicí\nLKUO  ·  Staženo"));
      case 11: return Click(TEXT("Na dráze  ·  rychlý start"));
      default: break;
    }
    auto* HUD = Cast<AFlyingFlightHUD>(PC->GetHUD());
    TActorIterator<AFlyingCoreSimAircraftActor> Plane(World);
    if (!Plane || !HUD || PC->GetViewTarget() != *Plane) return false;
    auto* Sim = Plane->FindComponentByClass<UFlyingCoreSimComponent>();
    if (!Sim || !Sim->UsesTrainer() || !Sim->bAutoAdvance || Sim->GetCurrentSnapshot().StepIndex < 240) return false;
    switch (Stage)
    {
      case 2:
        Test.TestTrue(TEXT("Cold trainer on LKCTRE strip"), HUD->Flight.runway && HUD->Flight.wow &&
          !HUD->Flight.running && !HUD->Systems.volts && HUD->Setup.manual);
        return Press(PC, EKeys::F7, IE_Pressed);
      case 3: return Press(PC, EKeys::F7, IE_Released);
      case 4:
        if (HUD->SystemPage != 0) return false;
        FScreenshotRequest::RequestScreenshot(TEXT("MenuCold.png"),true,false);
        ++Stage;
        return false;
      case 5: case 10: return Press(PC, EKeys::M, IE_Pressed);
      case 8:
        Test.TestTrue(TEXT("Airborne LKUO with JSBSim"), HUD->Departure==TEXT("LKUO") &&
            HUD->Flight.agl>390 && HUD->Flight.agl<520 && HUD->Flight.running && HUD->Systems.ap==1);
        return Press(PC,EKeys::C,IE_Pressed);
      case 9:
        if (!HUD->bExterior || Sim->GetCurrentSnapshot().SimulationTimeSeconds < 18) return false;
        PC->InputKey(FInputKeyEventArgs(nullptr,FInputDeviceId::CreateFromInternalId(0),EKeys::C,IE_Released,FPlatformTime::Cycles64()));
        FScreenshotRequest::RequestScreenshot(TEXT("MenuLkuo.png"),true,false);
        ++Stage;
        return false;
      case 13:
        Test.TestTrue(TEXT("Assisted trainer on LKCTRE strip"), HUD->Flight.runway && HUD->Flight.wow &&
            HUD->Systems.volts>20 && !HUD->Setup.manual);
        return Press(PC,EKeys::I,IE_Pressed);
      case 14: return Press(PC,EKeys::I,IE_Released);
      case 15:
        if (!HUD->Flight.running || HUD->Flight.rpm<770) return false;
        FScreenshotRequest::RequestScreenshot(TEXT("MenuReady.png"),true,false);
        ++Stage;
        return false;
      default: return true;
    }
  }
};

class FCheckLocationStart : public IAutomationLatentCommand
{
  FAutomationTestBase& Test;
  double Deadline = FPlatformTime::Seconds() + 300;
  int LastStage = -1;
  const bool bPrepare = FParse::Param(FCommandLine::Get(),TEXT("TestPrepareScene"));
  const bool bCrossing = FParse::Param(FCommandLine::Get(), TEXT("TestLKUO"));
  int32 Stage = 0;
  bool bCaptured = false;

public:
  explicit FCheckLocationStart(FAutomationTestBase& Owner) : Test(Owner) {}
  bool Update() override
  {
    // Each transition gets a bounded wait. Installing and loading the world
    // are independent of how long it takes to render the airborne leg.
    if (LastStage != Stage)
    {
      LastStage = Stage;
      Deadline = FPlatformTime::Seconds() + (bPrepare && Stage == 1 ? 3000. : 300.);
    }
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
    if (bPrepare && Stage == 2)
    {
      if (auto Button = FindButton(Window,TEXT("Na dráze  ·  ruční start")))
      {
        Button->SimulateClick();
        Stage=5;
      }
      return false;
    }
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
      }
      // An already installed destination may still require missing corridor cells.
      // Only skip preparation when the launch button is actually available.
      if (Stage == 4 && !Button && FindButton(Window, Steps[5]))
      {
        Stage = 5;
        return false;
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
    if (bPrepare)
    {
      auto* HUD = Cast<AFlyingFlightHUD>(World->GetFirstPlayerController()->GetHUD());
      if (!HUD || Sim->GetCurrentSnapshot().StepIndex < 300) return false;
      if (Stage == 6)
      {
        Test.TestTrue(TEXT("Installed scene uses the prepared local runway"), Sim->UsesTrainer() &&
           !HUD->SceneFolder.IsEmpty() && HUD->Flight.runway && HUD->Flight.wow && !HUD->Flight.running &&
           FMath::Abs(FMath::FindDeltaAngleDegrees(HUD->RunwayHeading, double(HUD->Flight.heading))) < 3.);
        TActorIterator<AFlyingRegionalWorld> Region(World);
        if (!Region || !Region->FlightLandscape || Region->FlightLandscape->Boundary.Num()!=4)
        {
          Test.AddError(TEXT("Missing full flight footprint"));
          return true;
        }
        const auto& Corners = Region->FlightLandscape->Boundary;
        for (int I=0; I<4; ++I)
          Test.TestTrue(TEXT("Detail covers full 10 km side"), (Corners[I]-Corners[(I+1)%4]).Size() > 9900.);
        Test.AddInfo(FString::Printf(TEXT("Prepared %s on runway %s, heading %.2f"), *HUD->Departure,*HUD->Runway,HUD->Flight.heading));
        World->GetFirstPlayerController()->InputKey(FInputKeyEventArgs(nullptr,FInputDeviceId::CreateFromInternalId(0),EKeys::C,IE_Pressed,FPlatformTime::Cycles64()));
        ++Stage;
        return false;
      }
      if (Stage == 7)
      {
        if (!HUD->bExterior || Sim->GetCurrentSnapshot().SimulationTimeSeconds < 7.) return false;
        FScreenshotRequest::RequestScreenshot(TEXT("PreparedRunway.png"),true,false);
        ++Stage;
        return false;
      }
      return !FScreenshotRequest::IsScreenshotRequested();
    }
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
    if (Sim->UsesTrainer())
    {
      TActorIterator<AFlyingRegionalWorld> Region(World);
      auto* HUD = Cast<AFlyingFlightHUD>(World->GetFirstPlayerController()->GetHUD());
      Test.TestTrue(TEXT("Trainer landscape and HUD"), Region && Region->FlightLandscape && HUD && HUD->Systems.gps && HUD->Flight.running);
      if (bCrossing)
        Test.TestTrue(TEXT("GPS tracked the streamed destination"), HUD && HUD->Destination == TEXT("LKUO") &&
            HUD->Systems.distance < 180 && HUD->CatalogMaps.Num() >= 2 && HUD->Flight.agl > 100);
    }
    if (bCrossing || !Sim->UsesTrainer())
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
  if (FParse::Param(FCommandLine::Get(),TEXT("TestTrainerMenu")))
  {
    ADD_LATENT_AUTOMATION_COMMAND(FCheckTrainerSelection(*this));
  }
  else
  {
    ADD_LATENT_AUTOMATION_COMMAND(FCheckLocationStart(*this));
  }
  return true;
}
#endif
