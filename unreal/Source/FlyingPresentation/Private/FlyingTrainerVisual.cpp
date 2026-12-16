#include "Camera/CameraComponent.h"
#include "CanvasItem.h"
#include "Components/PointLightComponent.h"
#include "Components/TextRenderComponent.h"
#include "Engine/Canvas.h"
#include "Engine/Engine.h"
#include "Engine/TextureRenderTarget2D.h"
#include "FlyingCoreSimAircraftActor.h"
#include "FlightLights.h"
#include "GameFramework/SpringArmComponent.h"
#include "Kismet/KismetRenderingLibrary.h"
#include "Materials/MaterialInstanceDynamic.h"
#include "Misc/FileHelper.h"
#include "ProceduralMeshComponent.h"
#include "RegionalFlight.h"
#include "Serialization/MemoryReader.h"
#include "TrainerPanel.h"

namespace P = TrainerPanel;
namespace
{
void BuildPropellerArc(UProceduralMeshComponent &Mesh, UMaterialInterface *Material)
{
  // Approximate the blade's angular exposure. A full-RPM shutter should
  // reveal the landscape between the two blades instead of freezing them.
  constexpr int32 Steps = 128;
  constexpr double Radius[] = {12., 24., 67., 80., 83., 85.};
  constexpr float Opacity[] = {.20f, .145f, .075f, .055f, .085f, 0.f};
  TArray<FVector> P, Normals;
  TArray<FLinearColor> Colors;
  TArray<int32> Faces;
  for (int32 I = 0; I < UE_ARRAY_COUNT(Radius); ++I)
    for (int32 J = 0; J < Steps; ++J)
    {
      double Angle = 2. * PI * J / Steps;
      P.Emplace(0, Radius[I] * FMath::Cos(Angle), Radius[I] * FMath::Sin(Angle));
      Normals.Add(FVector::ForwardVector);
      const float Alpha = Opacity[I] * (1.f + .26f * float(FMath::Cos(2 * Angle)));
      const float Tone = I >= 4 ? .9f : .052f;
      Colors.Emplace(Tone, Tone, Tone, Alpha);
      if (I > 0)
      {
        const int32 A = (I - 1) * Steps + J, B = (I - 1) * Steps + (J + 1) % Steps;
        Faces.Append({A, B, A + Steps, B, B + Steps, A + Steps});
      }
    }
  Mesh.CreateMeshSection_LinearColor(1, P, Faces, Normals, TArray<FVector2D>(), Colors,
                                     TArray<FProcMeshTangent>(), false, false);
  Mesh.SetMaterial(1, Material);
  Mesh.SetMeshSectionVisible(1, false);
}
} // namespace

bool AFlyingCoreSimAircraftActor::LoadTrainer()
{
  TArray<uint8> Bytes;
  auto *Material = LoadObject<UMaterialInterface>(
      nullptr, TEXT("/Game/Flying/RegionalPreview/LKCTRE/Flight/M_TrainerCockpit.M_TrainerCockpit"));
  auto *Paint = LoadObject<UMaterialInterface>(
      nullptr, TEXT("/Game/Flying/RegionalPreview/LKCTRE/Flight/M_FlightDayPaint.M_FlightDayPaint"));
  auto *Glass = LoadObject<UMaterialInterface>(
      nullptr, TEXT("/Game/Flying/RegionalPreview/LKCTRE/Flight/M_FlightDayGlass.M_FlightDayGlass"));
  auto *Screens = LoadObject<UMaterialInterface>(
      nullptr,
      TEXT("/Game/Flying/RegionalPreview/LKCTRE/Flight/M_TrainerLiveDisplays.M_TrainerLiveDisplays"));
  auto *Arc = LoadObject<UMaterialInterface>(
      nullptr, TEXT("/Game/Flying/RegionalPreview/LKCTRE/Flight/M_FlightDayArc.M_FlightDayArc"));
  auto *Rain = LoadObject<UMaterialInterface>(
      nullptr, TEXT("/Game/Flying/RegionalPreview/LKCTRE/Flight/M_FlightRunoff.M_FlightRunoff"));
  if (!Rain || !Arc || !Material || !Paint || !Glass || !Screens ||
      !FFileHelper::LoadFileToArray(Bytes, *(FPaths::ProjectSavedDir() / TEXT("LKCTREFlight/trainer.bin"))) ||
      Bytes.Num() < 8 || FMemory::Memcmp(Bytes.GetData(), "SKYHAWK5", 8))
    return false;
  ExteriorGlass = Glass;
  WetGlass = UMaterialInstanceDynamic::Create(Rain, this);
  TInlineComponentArray<UPrimitiveComponent *> Prototype(this);
  for (auto *Component : Prototype)
  {
    Component->SetVisibility(false);
    Component->SetCollisionEnabled(ECollisionEnabled::NoCollision);
  }
  TrainerDisplay = UKismetRenderingLibrary::CreateRenderTarget2D(this, 1536, 512, RTF_RGBA16f);
  if (!TrainerDisplay)
    return false;
  auto *DisplayMaterial = UMaterialInstanceDynamic::Create(Screens, this);
  DisplayMaterial->SetTextureParameterValue(TEXT("Screen"), TrainerDisplay);
  FMemoryReader Data(Bytes);
  Data.Seek(8);
  TrainerPivots.SetNumUninitialized(P::Count);
  TrainerAxes.SetNumUninitialized(P::Count);
  for (int32 Part = 0; Part < P::Count; ++Part)
  {
    if (Data.TotalSize() - Data.Tell() < 32)
      return false;
    FVector3f Pivot, Axis;
    Data << Pivot << Axis;
    TrainerPivots[Part] = FVector(Pivot);
    TrainerAxes[Part] = FVector(Axis).GetSafeNormal();
    int32 N = 0, T = 0;
    Data << N << T;
    if (N <= 0 || N > 300000 || T <= 0 || T > 400000 || Data.TotalSize() - Data.Tell() < 48 * N + 12 * T)
      return false;
    TArray<FVector> Vertices, Normals;
    TArray<FLinearColor> Colors;
    TArray<FVector2D> UV;
    TArray<int32> Indices;
    for (int32 I = 0; I < N; ++I)
    {
      FVector3f V, Normal, Color;
      FVector2f Tex;
      float Finish;
      Data << V << Normal << Color << Finish << Tex;
      Vertices.Add(FVector(V));
      Normals.Add(FVector(Normal));
      Colors.Add(FLinearColor(Color.X, Color.Y, Color.Z, Finish));
      UV.Add(FVector2D(Tex));
    }
    Indices.SetNumUninitialized(T * 3);
    Data.Serialize(Indices.GetData(), 12 * T);
    for (int32 Index : Indices)
      if (!Vertices.IsValidIndex(Index))
        return false;
    auto *Mesh = NewObject<UProceduralMeshComponent>(this);
    Mesh->SetupAttachment(SceneRoot);
    Mesh->SetRelativeLocation(FVector(Pivot));
    Mesh->SetCollisionEnabled(ECollisionEnabled::NoCollision);
    Mesh->SetCanEverAffectNavigation(false);
    Mesh->CreateMeshSection_LinearColor(0, Vertices, Indices, Normals, UV, Colors, TArray<FProcMeshTangent>(),
                                        false, false);
    UMaterialInterface *Surface = Material;
    if (Part == 1)
      Surface = Glass;
    if (Part == 17 || (Part >= 10 && Part <= 16))
      Surface = Paint;
    if (Part == 18)
      Surface = DisplayMaterial;
    if (Part == 1 || Part == 18)
      Mesh->SetCastShadow(false);
    Mesh->SetMaterial(0, Surface);
    if (Part == 2)
      BuildPropellerArc(*Mesh, Arc);
    Mesh->RegisterComponent();
    TrainerParts.Add(Mesh);
  }
  // Face labels sit on the sloped dashboard, below the moving hands.
  auto Label = [&](const TCHAR *Text, double Y, double Z, double Depth, float Size) {
    auto *Mark = NewObject<UTextRenderComponent>(this);
    Mark->SetupAttachment(SceneRoot);
    Mark->SetHorizontalAlignment(EHTA_Center);
    Mark->SetVerticalAlignment(EVRTA_TextCenter);
    Mark->SetWorldSize(Size);
    Mark->SetText(FText::FromString(Text));
    Mark->SetTextRenderColor(FColor(224, 231, 215));
    Mark->SetCastShadow(false);
    Mark->SetCollisionEnabled(ECollisionEnabled::NoCollision);
    Mark->SetRelativeLocationAndRotation(
        FVector((126. + (Z - 134.) * .23 - Depth) * 1.01059 - 68., Y * .97795, Z - 99.85),
        FRotator(13., 180., 0.));
    Mark->RegisterComponent();
  };
  const TCHAR *Names[] = {TEXT("KNOTS"), TEXT("HDG"), TEXT("M/S"), TEXT("x100")};
  for (int I = 0; I < 4; ++I)
  {
    const double Y = -13.5 + 9 * I;
    Label(Names[I], Y, 125.51, 1.09, .66f);
    const auto Dial = [&](double Degrees, const FString &Number) {
      const double Radians = FMath::DegreesToRadians(Degrees);
      Label(*Number, Y + 2.28 * FMath::Sin(Radians), 126.45 + 2.20 * FMath::Cos(Radians), 1.09, .65f);
    };
    if (I == 0)
      for (int K = 0; K <= 140; K += 20)
        Dial(K * 2.35, FString::FromInt(K));
    if (I == 1)
    {
      const TCHAR *Compass[] = {TEXT("N"), TEXT("3"),  TEXT("6"),  TEXT("E"), TEXT("12"), TEXT("15"),
                                TEXT("S"), TEXT("21"), TEXT("24"), TEXT("W"), TEXT("30"), TEXT("33")};
      for (int K = 0; K < 12; ++K)
        Dial(K * 30, Compass[K]);
    }
    if (I == 2)
      for (int K = -10; K <= 10; K += 5)
        Dial(K * 14, FString::FromInt(K));
    if (I == 3)
    {
      for (int K = 0; K <= 30; K += 5)
        Dial(K * 10.5, FString::FromInt(K));
      Label(TEXT("RPM"), Y, 127.34, 1.09, .62f);
    }
  }
  // Face legends use the same local centres as hit testing and animation.
  auto Letter = [&](int Part, const TCHAR *Caption, float Size) {
    auto *Mark = NewObject<UTextRenderComponent>(this);
    Mark->SetupAttachment(TrainerParts[Part]);
    Mark->SetHorizontalAlignment(EHTA_Center);
    Mark->SetVerticalAlignment(EVRTA_TextCenter);
    Mark->SetWorldSize(Size);
    Mark->SetText(FText::FromString(Caption));
    Mark->SetTextRenderColor(FColor(230, 235, 222));
    Mark->SetCastShadow(false);
    Mark->SetCollisionEnabled(ECollisionEnabled::NoCollision);
    Mark->SetRelativeLocationAndRotation(FVector(-.04, 0, .01), FRotator(13., 180., 0.));
    Mark->RegisterComponent();
  };
  for (int I = P::Left; I < P::Nav; ++I)
  {
    const int K = P::KeyIndex(I);
    if (K < P::SpeedSource)
    {
      const double Y = (P::Screen(I) ? 17. : -17.) + (K < 2 ? -14.45 : 14.45);
      Label(P::Legend(I), Y, K % 2 ? 147.81 : 136.02, .755, .57f);
    }
    else
      Letter(I, P::Legend(I), K >= P::PageKey ? .75f : .55f);
  }
  for (int I = 0; I < 12; ++I)
    Label(P::Legend(P::Master + I), -37. + I * 1.94, 118.19, 2.38, .55f);
  for (int I = 0; I < 6; ++I)
    Label(P::Legend(P::Breakers + I), 21. + I * 2.6, 118.15, 2.2, .56f);
  Label(P::Legend(P::Nav), 13.5, 118.35, 2.38, .75f);
  Label(P::Legend(P::Landing), 16.75, 118.35, 2.38, .75f);
  Label(TEXT("PANEL    LIGHTS"), -37.95, 147., .25, .79f);
  Label(TEXT("DIM      CABIN"), -37.95, 144.04, .25, .73f);
  Label(TEXT("PFD       MFD"), -37.95, 140., .25, .69f);
  Label(TEXT("MAP      FLOOD"), -37.95, 136., .25, .68f);
  Label(TEXT("F T   0 1"), 37.75, 141.98, .28, 1.12f);
  Label(TEXT("SKYHAWK"), 37.75, 140.58, .28, .8f);
  Label(TEXT("CAUTION"), 37.75, 135.37, .28, .7f);
  Label(TEXT("CABIN AIR"), 37.75, 133.64, .25, .71f);
  Label(TEXT("CIRCUIT BREAKERS"), 27.5, 119.45, .32, .82f);
  Label(TEXT("MASTER    ENGINE    FLAPS            LIGHTS    AVIONICS"), -26., 119.62, .3, .68f);
  for (int I = P::Throttle; I <= P::Trim; ++I)
    Label(P::Legend(I), TrainerPivots[I].Y / .97795, 120., .3, .96f);
  // A perpendicular inspection view keeps controls reachable even behind the yokes.
  InstrumentCamera->SetRelativeLocation(FVector(-52., 0., 24.55));
  InstrumentCamera->SetRelativeRotation(FRotator(-13., 0., 0.));
  InstrumentCamera->SetConstraintAspectRatio(false);
  InstrumentCamera->PostProcessSettings.bOverride_AutoExposureBias = true;
  InstrumentCamera->PostProcessSettings.AutoExposureBias = -.95f;
  InstrumentCamera->bOverrideAspectRatioAxisConstraint = true;
  InstrumentCamera->SetAspectRatioAxisConstraint(AspectRatio_MaintainXFOV);
  auto Lamp = [&](FVector Location, FLinearColor Tint, float Radius) {
    auto *Light = NewObject<UPointLightComponent>(this);
    Light->SetupAttachment(SceneRoot);
    Light->SetRelativeLocation(Location);
    Light->SetLightColor(Tint);
    Light->SetAttenuationRadius(Radius);
    Light->SetCastShadows(false);
    Light->SetIntensity(0.f);
    Light->RegisterComponent();
    return Light;
  };
  TrainerMapLight = Lamp(FVector(30, -29, 36), FLinearColor(1.f, .48f, .21f), 46);
  TrainerCabinLight = Lamp(FVector(-10, 0, 73), FLinearColor(1.f, .88f, .72f), 129);
  CockpitFloodLight->SetCastShadows(false);
  FlightLamps = MakeShared<FAircraftLights>();
  if (!FlightLamps->Create(*this, *TrainerParts[16]))
    return false;
  UE_LOG(LogTemp, Display, TEXT("Flying Trainer One geometry loaded, %d components"), TrainerParts.Num());
  return Data.AtEnd() && !Data.IsError();
}

UTexture *AFlyingCoreSimAircraftActor::TrainerScreenCorners(TArray<FVector> &Corners) const
{
  if (!TrainerParts.IsValidIndex(18))
    return nullptr;
  const auto *Face = TrainerParts[18]->GetProcMeshSection(0);
  if (!Face || Face->ProcVertexBuffer.Num() != 8)
    return nullptr;
  for (const auto &Vertex : Face->ProcVertexBuffer)
    Corners.Add(Vertex.Position);
  return TrainerDisplay.Get();
}

FVector AFlyingCoreSimAircraftActor::TrainerControlCenter(int32 Part) const
{
  return TrainerParts.IsValidIndex(Part) ? TrainerParts[Part]->GetRelativeLocation() : FVector::ZeroVector;
}

void AFlyingCoreSimAircraftActor::UpdateTrainer(double Seconds, const FlightState &Flight, double Orbit,
                                                const FlightInput &Controls, const FlightWeather &Weather,
                                                double SimulationSeconds, const FTrainerPanel &Panel,
                                                float SkyBounce)
{
  if (TrainerParts.Num() != P::Count)
    return;
  for (int Part : {1, 2, 10, 11, 12, 13, 14, 15, 16, 17})
    TrainerParts[Part]->SetCustomPrimitiveDataFloat(0, SkyBounce);
  const auto Bus = Panel.PoweredState();
  FlightLamps->Update(Bus.ExteriorPower(P::Nav), Bus.ExteriorPower(P::Landing));
  const bool Outside = ActiveCameraMode == EFlyingCockpitCameraMode::ExteriorOrbit;
  auto *Glazing = Outside ? ExteriorGlass.Get() : static_cast<UMaterialInterface *>(WetGlass.Get());
  if (TrainerParts[1]->GetMaterial(0) != Glazing)
    TrainerParts[1]->SetMaterial(0, Glazing);
  TrainerParts[1]->SetVisibility(Outside || Weather.rain > .01);
  if (!Outside && Weather.rain > .01)
  {
    WetGlass->SetScalarParameterValue(TEXT("Rain"), Weather.rain / 9.);
    const float Speed = FMath::Clamp(Flight.airspeed / 55., 0., 1.);
    // Integrate the film speed instead of multiplying total time by current airspeed.
    RunoffPhase += Seconds * (.34 + 1.85 * Speed);
    WetGlass->SetScalarParameterValue(TEXT("FlightSeconds"), RunoffPhase);
    WetGlass->SetScalarParameterValue(TEXT("Airflow"), Speed);
  }
  const bool Spinning = Flight.rpm > 500;
  if (TrainerParts[2]->IsMeshSectionVisible(1) != Spinning)
  {
    TrainerParts[2]->SetMeshSectionVisible(0, !Spinning);
    TrainerParts[2]->SetMeshSectionVisible(1, Spinning);
    TrainerParts[2]->SetCastShadow(!Spinning);
  }
  TrainerParts[2]->AddLocalRotation(FRotator(0, 0, Flight.rpm * Seconds * 6));
  for (int32 I = 0; I < 3; ++I)
    TrainerParts[3 + I]->SetRelativeLocation(FVector(0, 0, 100 * Flight.gear[I]));
  const double Knots = Flight.airspeed * 1.94384;
  const double Deflection[] = {Knots * 2.35,           Flight.heading,         Flight.vertical * 14,
                               Flight.rpm * .105,      Controls.flaps * 32,    Controls.flaps * 32,
                               Controls.aileron * 17,  -Controls.aileron * 17, Controls.elevator * 22,
                               Controls.elevator * 22, Controls.rudder * 24};
  for (int32 I = 6; I <= 16; ++I)
    TrainerParts[I]->SetRelativeRotation(FQuat(TrainerAxes[I], FMath::DegreesToRadians(-Deflection[I - 6])));
  for (int32 I = 19; I <= 20; ++I)
    TrainerParts[I]->SetRelativeLocationAndRotation(TrainerPivots[I] + FVector(Controls.elevator * 3, 0, 0),
                                                    FRotator(0, 0, Controls.aileron * 52));
  for (int I = P::Throttle; I < P::Count; ++I)
  {
    const FTransform M = Panel.State.Motion(I, Controls, I == Panel.Held);
    TrainerParts[I]->SetRelativeLocationAndRotation(TrainerPivots[I] + M.GetTranslation(), M.GetRotation());
  }
  const bool Inspect = ActiveCameraMode == EFlyingCockpitCameraMode::Instruments;
  TrainerParts[18]->SetVisibility(!Inspect);
  TrainerParts[19]->SetVisibility(!Inspect);
  TrainerParts[20]->SetVisibility(!Inspect);
  InstrumentBacklight->SetIntensity((Inspect ? 165.f : 365.f) * Bus.Output(0));
  TrainerCabinLight->SetIntensity(440.f * Bus.Output(1));
  TrainerMapLight->SetIntensity(190.f * Bus.Output(4));
  CockpitFloodLight->SetIntensity(610.f * Bus.Output(5));
  ExteriorSpringArm->SetRelativeRotation(FRotator(-12, Orbit, 0));
  if (!Outside)
    DrawTrainerDisplays(Flight, Controls, Weather, Bus, Panel.Instruments);
}

void AFlyingCoreSimAircraftActor::DrawTrainerDisplays(const FlightState &Flight, const FlightInput &Controls,
                                                      const FlightWeather &Weather,
                                                      const FTrainerPanelState &Panel,
                                                      const TrainerState &Systems)
{
  UCanvas *Canvas = nullptr;
  FVector2D Size;
  FDrawToRenderTargetContext Context;
  UKismetRenderingLibrary::BeginDrawCanvasToRenderTarget(this, TrainerDisplay, Canvas, Size, Context);
  if (!Canvas)
    return;
  using Color = FLinearColor;
  const Color White(1.3f, 1.4f, 1.5f), Cyan(.12f, 1.25f, 1.6f), Green(.12f, 1.32f, .51f),
      Ink(.004f, .008f, .014f), Gold(1.5f, 1.05f, .08f);
  double Shift = 0;
  float Gain = 1.f;
  // The head-on view is composed after exposure. Preserve glyph opacity
  // when dimming it, otherwise the intensity would be multiplied twice.
  const bool Inspect = ActiveCameraMode == EFlyingCockpitCameraMode::Instruments;
  auto Illuminate = [&](Color C) {
    C *= Gain * (Inspect ? .92f : .55f);
    if (Inspect)
      C.A = 1.f;
    return C;
  };
  auto Rect = [&](double X, double Y, double W, double H, Color C) {
    FCanvasTileItem Item(FVector2D(X + Shift, Y), FVector2D(W, H), C * ((Inspect ? .97f : .54f) * Gain));
    Item.BlendMode = SE_BLEND_Opaque;
    Canvas->DrawItem(Item);
  };
  auto Line = [&](FVector2D A, FVector2D B, double Width, Color C) {
    A.X += Shift;
    B.X += Shift;
    Canvas->K2_DrawLine(A, B, float(Width), Illuminate(C));
  };
  auto Text = [&](FString Label, double X, double Y, double Scale, Color C) {
    Canvas->K2_DrawText(GEngine->GetLargeFont(), Label, FVector2D(X + Shift, Y),
                        FVector2D(Scale * 1.52, Scale * 1.52), Illuminate(C), 0, Color::Black,
                        FVector2D(1, 1), true, true);
  };
  Rect(0, 0, 1536, 512, Color::Black);
  for (int IDisplay = 0; IDisplay < 2; ++IDisplay)
  {
    const int Page = Panel.Page[IDisplay];
    Gain = Panel.Output(2 + IDisplay);
    if (Gain <= 0)
      continue;
    Shift = 768 * IDisplay;
    Rect(0, 0, 768, 512, Ink);
    if (Page == P::FlightPage)
    {
      // Clip the rotating horizon to the left screen with vertical spans.
      const double Bank = FMath::DegreesToRadians(Flight.roll);
      const double S = FMath::Sin(Bank), C = FMath::Cos(Bank);
      auto Attitude = [&](double X, double Y) { return FVector2D(384 + X * C + Y * S, 246 - X * S + Y * C); };
      const Color Sky(.018f, .17f, .46f), Earth(.205f, .074f, .023f);

      for (int X = 0; X < 768; X += 4)
      {
        double Y = FMath::Clamp(
            246. + (Flight.pitch * 8. - (X - 384) * S) / (FMath::Abs(C) < .001 ? .001 : C), 0., 512.);
        Rect(X, 0, 4, Y, C >= 0 ? Sky : Earth);
        Rect(X, Y, 4, 512 - Y, C >= 0 ? Earth : Sky);
      }
      for (int A = -30; A <= 30; A += 5)
      {
        const double Y = (Flight.pitch - A) * 8.;
        if (FMath::Abs(Y) > 116.)
          continue;
        const double W = A == 0 ? 176 : (A % 10 == 0 ? 77 : 36);
        Line(Attitude(-W, Y), Attitude(W, Y), A == 0 ? 5 : 3, White);
        if (A && A % 10 == 0)
        {
          auto P = Attitude(W + 28, Y);
          Text(FString::FromInt(FMath::Abs(A)), P.X, P.Y, 1.05, White);
        }
      }
      for (int Sign : {-1, 1})
      {
        Rect(384 + Sign * 98 - 49, 242, 98, 10, Ink);
        Rect(384 + Sign * 98 - 47, 244, 94, 5, Gold);
        Line({384., 246.}, {384. + Sign * 40, 268.}, 7, Gold);
      }
      // Fixed bank scale with a moving index above the attitude indicator.
      auto ArcPoint = [](double Degrees, double Radius) {
        double R = FMath::DegreesToRadians(Degrees);
        return FVector2D(384 + Radius * FMath::Sin(R), 246 - Radius * FMath::Cos(R));
      };
      for (int A = -60; A <= 60; A += 10)
        Line(ArcPoint(A, 180), ArcPoint(A, A % 30 == 0 ? 157 : 168), A % 30 == 0 ? 5 : 3, White);
      double RollMark = FMath::Clamp(-Flight.roll, -60., 60.);
      for (int Sign : {-1, 1})
        Line(ArcPoint(RollMark, 157), ArcPoint(RollMark + Sign * 5, 140), 6, Gold);
      Rect(146, 377, 476, 68, Ink);
      for (int K = -5; K <= 5; ++K)
      {
        const int Heading = FMath::FloorToInt(Flight.heading / 5.) * 5 + 5 * K;
        const double X = 384. + (Heading - Flight.heading) * 9.;
        if (X < 170 || X > 598)
          continue;
        int T = (Heading % 360 + 360) % 360;
        Rect(X - 1.5, 377, 3, T % 10 ? 9 : 17, White);
        if (T % 10 == 0)
          Text(FString::Printf(TEXT("%03d"), T), X, 415, 1., White);
      }
      if (Panel.Option(P::Bugs))
      {
        const double BugX =
            384 + FMath::Clamp(FMath::FindDeltaAngleDegrees(Flight.heading, double(Panel.Heading)) * 9.,
                               -231., 231.);
        Rect(BugX - 7, 377, 14, 9, Gold);
      }
      Line({373, 368}, {384, 385}, 5, Gold);
      Line({395, 368}, {384, 385}, 5, Gold);
      Rect(0, 0, 768, 56, Ink);
      Rect(0, 445, 768, 67, Ink);
      const bool IsFeet = Panel.Option(P::HeightUnits), MetricSpeed = Panel.Option(P::SpeedUnits);
      Text(FString::Printf(TEXT("%s %s"), Panel.Option(P::SpeedSource) ? TEXT("GS") : TEXT("IAS"),
                           MetricSpeed ? TEXT("KM/H") : TEXT("KT")),
           76, 27, 1.2, Cyan);
      Text(FString::Printf(TEXT("HDG   %03.0f"), Flight.heading), 384, 27, 1.5, White);
      Text(FString::Printf(TEXT("%s %s"), Panel.Option(P::HeightSource) ? TEXT("MSL") : TEXT("AGL"),
                           IsFeet ? TEXT("FT") : TEXT("M")),
           690, 27, 1.2, Cyan);
      for (int I = 0; I < 2; ++I)
      {
        const double X = I ? 622 : 0;
        const double Value = I ? Panel.Height(Flight) * (IsFeet ? 3.28084 : 1.)
                               : Panel.Velocity(Flight) * (MetricSpeed ? 3.6 : 1.94384);
        const int Step = I ? 20 : 10;
        Rect(X, 56, 146, 389, Color(.021f, .036f, .056f));
        for (int K = -4; K <= 4; ++K)
        {
          int V = (FMath::FloorToInt(Value / Step) + K) * Step;
          double Y = 246 + (Value - V) * 47 / Step;
          if (Y < 72 || Y > 426 || (V < 0 && !I))
            continue;
          Text(FString::FromInt(V), X + 73, Y, 1.18, White);
          Rect(X + (I ? 0 : 123), Y - 1, 23, 3, White);
        }
        Rect(X, 211, 146, 70, Ink);
        if (Panel.Option(P::Bugs))
        {
          const double Ref =
              I ? Panel.Altitude * (IsFeet ? 3.28084 : 1.) : Panel.Speed * (MetricSpeed ? 1.852 : 1.);
          const double Marker = FMath::Clamp(246. + (Value - Ref) * 47 / Step, 60., 440.);
          Rect(X + (I ? 0 : 130), Marker - 4, 16, 8, Gold);
        }
        Text(FString::Printf(TEXT("%.0f"), Value), X + 73, 246, 2., Green);
      }
      Text(Panel.Option(P::ClimbUnits) ? FString::Printf(TEXT("V/S %+.0f FPM"), Flight.vertical * 196.85)
                                       : FString::Printf(TEXT("V/S   %+.1f M/S"), Flight.vertical),
           171, 478, 1.36, White);
      Text(FString::Printf(TEXT("PITCH   %+.1f"), Flight.pitch), 548, 478, 1.36, Cyan);
    }
    else if (Page == P::EnginePage)
    {
      Rect(2, 0, 766, 65, Color(.012f, .055f, .1f));
      Text(TEXT("TRAINER    /    ENGINE"), 242, 32, 1.45, White);
      Text(Flight.running ? TEXT("RUN") : TEXT("OFF"), 682, 32, 1.55, Flight.running ? Green : Gold);
      Text(FString::Printf(TEXT("MIX %.0f%%"), 100. * Panel.FuelMixture()), 512, 32, 1.23,
           Panel.FuelMixture() > 0 ? Cyan : Gold);
      const double Values[] = {Flight.rpm, Systems.cht, Systems.oil, Systems.psi};
      const double Limits[] = {2700, 240, 118, 100};
      const TCHAR *Names[] = {TEXT("RPM"), TEXT("CHT   C"), TEXT("OIL   C"), TEXT("OIL  PSI")};
      for (int I = 0; I < 4; I++)
      {
        const double Y = 100 + I * 57;
        const bool Alarm = Values[I] > Limits[I] || (I == 3 && Flight.running && Values[I] < 25);
        Text(Names[I], 148, Y, 1.26, White);
        Rect(272, Y - 9, 300, 18, Color(.06f, .1f, .14f));
        Rect(272, Y - 9, 300 * FMath::Clamp(Values[I] / Limits[I], 0., 1.), 18, Alarm ? Gold : Green);
        Text(FString::Printf(TEXT("%.0f"), Values[I]), 662, Y, 1.5, Alarm ? Gold : White);
      }
      Text(FString::Printf(TEXT("L %.1f    R %.1f L    /   %.1f L/H    /   %.1f V"), Systems.left,
                           Systems.right, Systems.flow, Systems.volts),
           384, 329, 1.21, Cyan);
      // Wind is shown as the direction it comes from in true degrees.
      const double Speed = FMath::Sqrt(Weather.wind[0] * Weather.wind[0] + Weather.wind[1] * Weather.wind[1]);
      const int WindFrom =
          FMath::RoundToInt(FMath::RadiansToDegrees(FMath::Atan2(-Weather.wind[1], -Weather.wind[0])) +
                            360.) %
          360;
      Rect(20, 362, 728, 68, Color(.012f, .04f, .074f));
      Text(Speed < .25 ? FString(TEXT("WIND   CALM"))
                       : FString::Printf(TEXT("WIND   %03d / %.0f KT"), WindFrom, Speed * 1.94384),
           236, 398, 1.22, Cyan);
      Text(FString::Printf(TEXT("VIS   %.1f KM"), Weather.visibility * .001), 604, 398, 1.22,
           Weather.visibility < 1500 ? Gold : White);
      Rect(22, 440, 726, 3, Color(.1f, .25f, .3f));
      Text(Controls.brakeLeft > .1 ? TEXT("BRAKE") : TEXT("FREE"), 151, 478, 1.2,
           Controls.brakeLeft > .1 ? Gold : Green);
      Text(FString::Printf(TEXT("TRIM   %+.0f %%"), Controls.trim * 100), 554, 478, 1.2, Cyan);
    }
    else
    {
      const TCHAR *Titles[] = {TEXT("CONTROLS"), TEXT("WEATHER"), TEXT("LOCAL POSITION"), TEXT("REFERENCES")};
      Rect(0, 0, 768, 68, Color(.012f, .055f, .1f));
      Text(Titles[Page - P::ControlsPage], 228, 34, 1.46, White);
      Text(IDisplay ? TEXT("MFD") : TEXT("PFD"), 667, 34, 1.38, Cyan);
      int Row = 0;
      auto Item = [&](const TCHAR *Name, const FString &Value) {
        const double Y = 110 + Row++ * 69;
        Rect(28, Y + 30, 712, 2, Color(.035f, .09f, .12f));
        Text(Name, 202, Y, 1.35, White);
        Text(Value, 558, Y, 1.48, Cyan);
      };
      auto Pct = [&](const TCHAR *Name, double V) { Item(Name, FString::Printf(TEXT("%.1f %%"), 100. * V)); };
      if (Page == P::ControlsPage)
      {
        Pct(TEXT("THROTTLE"), Controls.throttle);
        Pct(TEXT("MIXTURE"), Panel.FuelMixture());
        Pct(TEXT("FLAPS"), Controls.flaps);
        Pct(TEXT("TRIM"), Controls.trim);
        Pct(TEXT("BRAKES   L"), Controls.brakeLeft);
        Pct(TEXT("BRAKES   R"), Controls.brakeRight);
      }
      else if (Page == P::WeatherPage)
      {
        Item(TEXT("WIND   NORTH"), FString::Printf(TEXT("%+.1f M/S"), Weather.wind[0]));
        Item(TEXT("WIND   EAST"), FString::Printf(TEXT("%+.1f M/S"), Weather.wind[1]));
        Item(TEXT("VISIBILITY"), FString::Printf(TEXT("%.0f M"), Weather.visibility));
        Item(TEXT("PRECIP"), FString::Printf(TEXT("%.1f MM/H"), Weather.rain));
        Pct(TEXT("CLOUDS"), Weather.coverage);
        Pct(TEXT("WETNESS"), Weather.wetness);
      }
      else if (Page == P::PositionPage)
      {
        Item(TEXT("EAST"), FString::Printf(TEXT("%+.0f M"), Flight.east));
        Item(TEXT("NORTH"), FString::Printf(TEXT("%+.0f M"), -Flight.south));
        Item(TEXT("HEIGHT   AGL"), FString::Printf(TEXT("%.1f M"), Flight.agl));
        Item(TEXT("TRUE HDG"), FString::Printf(TEXT("%03.0f DEG"), Flight.heading));
        Item(TEXT("GROUND SPEED"), FString::Printf(TEXT("%.1f KT"), Flight.groundSpeed * 1.94384));
        Item(TEXT("CONTACT"),
             Flight.wow ? (Flight.runway ? TEXT("RUNWAY") : TEXT("GROUND")) : TEXT("AIRBORNE"));
      }
      else
      {
        Item(TEXT("HEADING"), FString::Printf(TEXT("%03d DEG"), Panel.Heading));
        Item(Panel.Option(P::SpeedSource) ? TEXT("GS") : TEXT("IAS"),
             Panel.Option(P::SpeedUnits) ? FString::Printf(TEXT("%.1f KM/H"), Panel.Speed * 1.852)
                                         : FString::Printf(TEXT("%d KT"), Panel.Speed));
        Item(Panel.Option(P::HeightSource) ? TEXT("MSL") : TEXT("AGL"),
             Panel.Option(P::HeightUnits) ? FString::Printf(TEXT("%.0f FT"), Panel.Altitude * 3.28084)
                                          : FString::Printf(TEXT("%d M"), Panel.Altitude));
        Item(TEXT("MARKERS"), Panel.Option(P::Bugs) ? TEXT("ON") : TEXT("OFF"));
        Item(TEXT("V/S UNIT"), Panel.Option(P::ClimbUnits) ? TEXT("FT/MIN") : TEXT("M/S"));
        Pct(TEXT("BRIGHTNESS"), Gain);
      }
    }
    Rect(21. + Page * 128., 506, 86, 6, Cyan);
  }
  UKismetRenderingLibrary::EndDrawCanvasToRenderTarget(this, Context);
}
