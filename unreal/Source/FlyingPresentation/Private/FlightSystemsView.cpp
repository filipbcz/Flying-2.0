#include "FlyingFlightHUD.h"
#include "FlightDataPaths.h"
#include "CesiumGeoreference.h"
#include "LocationCatalog.h"
#include "RegionalFlight.h"
#include "Components/AudioComponent.h"
#include "Engine/Canvas.h"
#include "Engine/Engine.h"
#include "Engine/Texture2D.h"
#include "GameFramework/PlayerController.h"
#include "GameFramework/PlayerInput.h"
#include "Misc/FileHelper.h"
#include "Sound/SoundWaveProcedural.h"

namespace
{
constexpr int Rows[] = {12, 12, 6, 11};
const TCHAR *Fix[] = {TEXT("LKCTRE"), TEXT("NW"), TEXT("WEST"), TEXT("SE"), TEXT("NE")};
const TCHAR *Feed[] = {TEXT("LEFT"), TEXT("RIGHT"), TEXT("BOTH"), TEXT("OFF")};
const TCHAR *Mags[] = {TEXT("OFF"), TEXT("LEFT"), TEXT("RIGHT"), TEXT("BOTH")};
const TCHAR *Modes[] = {TEXT("OFF"), TEXT("HDG + ALT"), TEXT("GPS + ALT")};
FString FolderPath()
{
  return FPaths::ProjectSavedDir() / TEXT("LKCTREFlight");
}
FString Freq(int khz)
{
  return FString::Printf(TEXT("%d.%03d"), khz / 1000, khz % 1000);
}
float DeckScale(int w, int h)
{
  return FMath::Min(w / 1140.f, h / 690.f);
}

UTexture2D *MakeChart(const FString& SceneFolder)
{
  TArray<uint8> Bytes;
  if (!FFileHelper::LoadFileToArray(Bytes, *((SceneFolder.IsEmpty() ? FolderPath() : SceneFolder) / TEXT("airspace.bin"))) ||
      Bytes.Num() != 40 + 5 * 1024 * 1024 || FMemory::Memcmp(Bytes.GetData(), "LKAIR001", 8))
    return nullptr;
  auto *Texture = UTexture2D::CreateTransient(1024, 1024, PF_B8G8R8A8);
  auto &Bulk = Texture->GetPlatformData()->Mips[0].BulkData;
  auto *Pixels = static_cast<FColor *>(Bulk.Lock(LOCK_READ_WRITE));
  constexpr FColor Palette[] = {FColor(69, 99, 84),   FColor(133, 128, 85),  FColor(33, 69, 62),
                                FColor(45, 115, 157), FColor(187, 151, 121), FColor(210, 205, 166),
                                FColor(13, 28, 40)};
  for (int I = 0; I < 1024 * 1024; I++)
  {
    auto *Cell = Bytes.GetData() + 40 + I * 5;
    FColor C = Palette[FMath::Min<int32>(Cell[2], 6)];
    const int H = Cell[0] + 256 * Cell[1];
    if (Cell[2] < 3 && H % 100 < 9)
    {
      C.R += 18;
      C.G += 19;
      C.B += 12;
    }
    if (Cell[2] == 6) C.A = 0;
    Pixels[I] = C;
  }
  Bulk.Unlock();
  Texture->NeverStream = true;
  Texture->UpdateResource();
  return Texture;
}
} // namespace

void FRegionalFlight::Transmit(APlayerController &PC)
{
  const auto &Z = Panel.Instruments;
  const bool Info = Command.com == 118000;
  if (!Z.com || (Command.com != 123450 && !Info) || !Command.volume)
  {
    Notice = !Z.com            ? TEXT("COM  /  NO POWER")
             : !Command.volume ? TEXT("COM  /  MUTED")
                               : TEXT("COM  /  NO REPLY");
    NoticeUntil = Steps + 720;
    return;
  }
  const int Direction =
      (FMath::RoundToInt(FMath::RadiansToDegrees(FMath::Atan2(-Weather.wind[1], -Weather.wind[0]))) + 360) %
      360;
  const int Speed = FMath::RoundToInt(FVector2D(Weather.wind[0], Weather.wind[1]).Size() * 1.94384);
  const int TenthsKm = FMath::RoundToInt(Weather.visibility / 100.);
  const int Range = TenthsKm / 10;
  const double Bearing = FMath::DegreesToRadians(RunwayHeading);
  const bool Reverse = Weather.wind[0] * FMath::Cos(Bearing) + Weather.wind[1] * FMath::Sin(Bearing) > 0;
  TArray<int> Words;
  auto Digits = [&](int Number, int Width) {
    for (int Place = Width == 3 ? 100 : Width == 2 ? 10 : 1; Place; Place /= 10)
      Words.Add(Number / Place % 10);
  };
  if (Info)
  {
    Words.Add(12);
    if (Speed)
    {
      Words.Add(13);
      Digits(Direction, 3);
      Words.Add(14);
      Digits(Speed, Speed < 10 ? 1 : 2);
      Words.Add(15);
    }
    else
      Words.Add(16);
    Words.Add(17);
    if (!TenthsKm)
      Words.Add(27);
    else
    {
      Digits(Range, Range < 10 ? 1 : 2);
      if (TenthsKm % 10)
      {
        Words.Add(28);
        Digits(TenthsKm % 10, 1);
      }
      Words.Add(18);
    }
    Words.Add(Weather.rain > .1 ? (Climate.season == 3 ? 20 : 19) : 21);
    Words.Add(22);
    RadioMessage = FString::Printf(
        TEXT("WX   %03d / %02d KT     VIS %.1f KM    %s"), Direction, Speed, TenthsKm * .1,
        Weather.rain > .1 ? (Climate.season == 3 ? TEXT("SNOW") : TEXT("RAIN")) : TEXT("DRY"));
  }
  else
  {
    FString A,B;
    Runway.Split(TEXT("/"),&A,&B);
    const FString Active = Reverse ? B : A;
    Words = {23,11};
    Digits(FCString::Atoi(*Active),2);
    RadioMessage = TEXT("LOCAL   5 BY 5    /    RWY ") + Active;
  }
  Channel = Command.com;
  RadioUntil = Steps + 240 * (Info ? 14 : 7);
  UE_LOG(LogTemp, Display, TEXT("Trainer COM %d  %s"), Command.com, *RadioMessage);
  if (FParse::Param(FCommandLine::Get(), TEXT("NoSound")))
    return;
  TArray<int16> Samples;
  FRandomStream Noise(673);
  for (int Word : Words)
  {
    TArray<uint8> Buffer;
    if (!FFileHelper::LoadFileToArray(Buffer,
                                      *(FlyingData::LibraryRoot() / TEXT("Shared/COM") / FString::Printf(TEXT("%d.wav"), Word))))
      return;
    FWaveModInfo InfoWave;
    if (!InfoWave.ReadWaveInfo(Buffer.GetData(), Buffer.Num()) || *InfoWave.pChannels != 1 ||
        *InfoWave.pSamplesPerSec != 22050 || *InfoWave.pBitsPerSample != 16)
      return;
    const auto *Audio = reinterpret_cast<const int16 *>(InfoWave.SampleDataStart);
    int End = InfoWave.SampleDataSize / 2;
    while (End > 1 && FMath::Abs(int(Audio[End - 1])) < 120)
      --End;
    float Low = 0, High = 0;
    for (int j = 0; j < End + 980; ++j)
    {
      Low += .58f * ((j < End ? Audio[j] : 0) - Low);
      High += .095f * (Low - High);
      Samples.Add(
          int16(FMath::Clamp((Low - High) * 1.6f + Noise.FRandRange(-135.f, 135.f), -23500.f, 23500.f)));
    }
  }
  if (!Receiver.IsValid())
  {
    Receiver = NewObject<UAudioComponent>(&PC);
    Receiver->bAutoActivate = false;
    Receiver->bAllowSpatialization = false;
    Receiver->RegisterComponent();
  }
  Receiver->Stop();
  auto *Wave = NewObject<USoundWaveProcedural>(Receiver.Get());
  Wave->SetSampleRate(22050);
  Wave->NumChannels = 1;
  Wave->Duration = Samples.Num() / 22050.f;
  Wave->QueueAudio(reinterpret_cast<uint8 *>(Samples.GetData()), Samples.Num() * 2);
  Receiver->SetSound(Wave);
  Receiver->SetVolumeMultiplier(Command.volume * .10f);
  Receiver->Play();
  UE_LOG(LogTemp, Display, TEXT("Trainer COM audio %d samples"), Samples.Num());
}

void FRegionalFlight::SetCold()
{
  auto &C = Command;
  auto &P = Panel.State;
  C.manual = 1;
  C.magnetos = 0;
  C.alternator = C.avionics = C.ap = 0;
  C.selector = 3;
  Controls.ignition = 0;
  Controls.throttle = 0;
  P.Mixture = 0;
  P.Switches = (1u << 3) | (1u << 6) | (1u << 8) | (1u << 9);

  Panel.OwnsThrottle = true;
  Controls.brakeLeft = Controls.brakeRight = 1;
}
void FRegionalFlight::DeckInput(APlayerController &PC)
{
  auto Tap = [&](FKey Key) { return PC.WasInputKeyJustPressed(Key); };
  if (Tap(EKeys::G))
    bMovingMap = !bMovingMap;
  if (Tap(EKeys::F7))
  {
    SystemPage = SystemPage < 0 ? 0 : -1;
    SystemRow = 0;
    Pointer = {535., 110.};
    WeatherRow = -1;
  }
  if (Tap(EKeys::F6))
    SystemPage = -1;
  if (Tap(EKeys::X))
  {
    Swap(Command.com, Command.standby);
    RadioUntil = 0;
  }
  if (Tap(EKeys::K))
    ++Command.transmission;
  if (Tap(EKeys::Z))
    Command.ap = Command.ap ? 0 : 1;
  Command.crank = Command.manual && PC.IsInputKeyDown(EKeys::J);
  if (SystemPage < 0)
    return;
  int W, H;
  PC.GetViewportSize(W, H);
  const float Scale = DeckScale(W, H);
  if (Scale <= 0)
    return;
  auto Page = [&](int P) {
    SystemPage = P;
    SystemRow = 0;
  };
  FKey Pages[] = {EKeys::One, EKeys::Two, EKeys::Three, EKeys::Four};
  for (int I = 0; I < 4; ++I)
    if (Tap(Pages[I]))
      Page(I);
  const bool Click = Tap(EKeys::LeftMouseButton);
  const int Wheel = int(Tap(EKeys::MouseScrollUp)) - int(Tap(EKeys::MouseScrollDown));
  FVector2D Move{};
  if (PC.PlayerInput)
    Move = {PC.PlayerInput->GetRawKeyValue(EKeys::MouseX), -PC.PlayerInput->GetRawKeyValue(EKeys::MouseY)};
  Pointer += Move / Scale;
  Pointer.X = FMath::Clamp(Pointer.X, 0., 1079.);
  Pointer.Y = FMath::Clamp(Pointer.Y, 0., 639.);
  if (Click && Pointer.Y >= 48 && Pointer.Y < 94)
    Page(int(Pointer.X / 270));
  const int Count = Rows[SystemPage];
  const bool InRow = Pointer.Y >= 108 && Pointer.Y < 108 + Count * 37 && Pointer.X < 519 && Pointer.X >= 18;
  if (InRow && (Click || Wheel || !Move.IsNearlyZero()))
    SystemRow = int((Pointer.Y - 108) / 37);
  SystemRow = (SystemRow + Count + Tap(EKeys::Down) - Tap(EKeys::Up)) % Count;
  const int I = SystemRow;
  int D = Wheel + Tap(EKeys::Right) - Tap(EKeys::Left) + Tap(EKeys::Enter);
  if (InRow && Click)
    D = Pointer.X < 315 ? -1 : 1;
  if (SystemPage == 0 && I == 8 && Command.manual &&
      (PC.IsInputKeyDown(EKeys::Enter) || (InRow && PC.IsInputKeyDown(EKeys::LeftMouseButton))))
    Command.crank = 1;
  if (!D)
    return;
  auto Cycle = [&](int &Value, int N) { Value = (Value + N + D) % N; };
  auto Message = [&](const TCHAR *Msg) {
    Notice = Msg;
    NoticeUntil = Steps + 720;
  };
  const bool Parked = State.wow && State.groundSpeed < .25 && !State.running && State.rpm < 10;
  auto &C = Command;
  auto &P = Panel.State;
  if (SystemPage == 0)
  {
    switch (I)
    {
    case 0:
      if (!Parked)
      {
        Message(TEXT("STOP ENGINE AND PARK FIRST"));
        break;
      }
      SetCold();
      break;
    case 1:
      P.Toggle(TrainerPanel::Master);
      break;
    case 2:
      C.alternator ^= 1;
      break;
    case 3:
      Cycle(C.selector, 4);
      if (P.IsOn(TrainerPanel::Fuel) != (C.selector != 3))
        P.Toggle(TrainerPanel::Fuel);
      break;
    case 4:
      P.Mixture = FMath::Clamp(P.Mixture + .05f * D, 0.f, 1.f);
      break;
    case 5:
      Controls.throttle = FMath::Clamp(Controls.throttle + .025 * D, 0., 1.);
      Panel.OwnsThrottle = true;
      break;
    case 6:
      Cycle(C.magnetos, 4);
      Controls.ignition = C.magnetos > 0;
      break;
    case 7:
      C.manual ^= 1;
      break;
    case 8:
      if (!C.manual)
        Controls.ignition = 1 - Controls.ignition;
      break;
    case 9:
      C.avionics ^= 1;
      break;
    case 10:
      P.Toggle(TrainerPanel::Park);
      break;
    case 11:
      P.Toggle(TrainerPanel::Landing);
      break;
    }
  }
  else if (SystemPage == 1)
  {
    const bool Fast = PC.IsInputKeyDown(EKeys::LeftShift) || PC.IsInputKeyDown(EKeys::RightShift);
    switch (I)
    {
    case 0:
      C.gps ^= 1;
      break;
    case 1:
      Cycle(C.waypoint, Destination.IsEmpty() ? 5 : 6);
      break;
    case 2:
      Cycle(C.ap, 3);
      break;
    case 3:
      C.heading = (C.heading + 360 + D * (Fast ? 10 : 1)) % 360;
      break;
    case 4:
      C.altitude = FMath::Clamp(C.altitude + D * (Fast ? 100 : 10), 400, 4000);
      break;
    case 5:
      C.radio ^= 1;
      break;
    case 6:
      C.standby = 118000 + (C.standby - 118000 + 19000 + D * 1000) % 19000;
      break;
    case 7:
      C.standby = 118000 + (C.standby - 118000 + 19000 + D * 25) % 19000;
      break;
    case 8:
      Swap(C.com, C.standby);
      RadioUntil = 0;
      break;
    case 9:
      C.volume = FMath::Clamp(C.volume + D, 0, 10);
      if (Receiver.IsValid())
        Receiver->SetVolumeMultiplier(C.volume * .1f);
      break;
    case 10:
      ++Command.transmission;
      break;
    case 11:
      C.standby = C.standby == 118000 ? 123450 : 118000;
      break;
    }
  }
  else if (SystemPage == 2)
  {
    if (!Parked)
    {
      Message(TEXT("LOAD ONLY WHEN PARKED WITH ENGINE OFF"));
      return;
    }
    int *Values[] = {&C.pilot, &C.passenger, &C.rear, &C.bags, &C.left, &C.right};
    constexpr int Max[] = {140, 140, 200, 54, 75, 75};
    int Old = *Values[I];
    *Values[I] = FMath::Clamp(Old + D * (I < 3 ? 5 : 1), I == 0 ? 40 : 0, Max[I]);
    if (LoadedMass(C) > 2300 * TrainerKg)
    {
      *Values[I] = Old;
      Message(TEXT("MAXIMUM TAKEOFF MASS EXCEEDED"));
    }
  }
  else
    C.faults ^= 1u << I;
}

void AFlyingFlightHUD::LoadCatalogMap(const flying::locations::Catalog& Data, const ACesiumGeoreference& Geo)
{
  using namespace flying::locations;
  CatalogMaps.Reset();
  MapBounds.Reset();
  for (const auto& [Key, Area] : Data.packages)
  {
    if (Area.starts.empty() || Area.cells.empty()) continue;
    FIntPoint Min(MAX_int32, MAX_int32), Max(MIN_int32, MIN_int32);
    for (const auto& [Col, Row] : Area.cells)
    {
      Min.X = FMath::Min(Min.X, Col);
      Min.Y = FMath::Min(Min.Y, Row);
      Max.X = FMath::Max(Max.X, Col+1);
      Max.Y = FMath::Max(Max.Y, Row+1);
    }
    const auto Path = Data.source.parent_path() / "previews" / Key;
    const auto Size = (Max-Min)*32;
    TArray<uint8> Pixels;
    if (Size.X <= 0 || Size.Y <= 0 || Size.X > 4096 || Size.Y > 4096 ||
        !FFileHelper::LoadFileToArray(Pixels, Path.c_str()) || Pixels.Num() != Size.X * Size.Y * 4) continue;
    auto* Texture = UTexture2D::CreateTransient(Size.X,Size.Y,PF_B8G8R8A8);
    auto& Bulk = Texture->GetPlatformData()->Mips[0].BulkData;
    FMemory::Memcpy(Bulk.Lock(LOCK_READ_WRITE), Pixels.GetData(), Pixels.Num());
    Bulk.Unlock();
    Texture->NeverStream = true;
    Texture->UpdateResource();
    const auto Local = [&](int Col,int Row)
    {
      auto P = Geo.TransformLongitudeLatitudeHeightPositionToUnreal(FVector(double(Col)/columns,double(Row)/rows,450.));
      return FVector2D(P.X, P.Y)*.01;
    };
    CatalogMaps.Add(Texture);
    MapBounds.Emplace(Local(Min.X,Max.Y),Local(Max.X,Min.Y));
  }
}

const TCHAR* AFlyingFlightHUD::FixName(int Index) const
{
  if (!Index && !Departure.IsEmpty()) return *Departure;
  return Index == UE_ARRAY_COUNT(Fix) ? *Destination : Fix[Index];
}

double AFlyingFlightHUD::DrawChart(float CenterX, float CenterY, float Size)
{
  const float S = Size / 330.f, X = CenterX - 798 * S, Y = CenterY - 320 * S;
  const auto &C = Setup;
  const auto &Z = Systems;
  const FLinearColor Aqua(.23, .94, .81), White(.86, .95, 1), Gold(1, .55, .13);
  auto Rect = [&](float x, float y, float w, float h, FLinearColor c) {
    DrawRect(c, X + x * S, Y + y * S, w * S, h * S);
  };
  auto Text = [&](float x, float y, FString t, FLinearColor c, float k = 1.13f) {
    DrawText(t, c, X + x * S, Y + y * S, GEngine->GetMediumFont(), k * S);
  };
  auto Line = [&](double x, double y, double u, double v, FLinearColor c, float w = 1.5f) {
    DrawLine(X + x * S, Y + y * S, X + u * S, Y + v * S, c, w * S);
  };

  if (!Chart)
    Chart = MakeChart(SceneFolder);
  const double Map = FMath::Max(Z.distance * 2.35, 4500.);
  constexpr double CX = 798, CY = 320;
  const double K = 330. / Map;
  auto DrawLayer = [&](UTexture2D* Tile, FVector2D Origin, FVector2D Extent)
  {
    if (!Tile || Extent.X <= 0 || Extent.Y <= 0) return;
    const double U = (Flight.east - Map*.5 - Origin.X)/Extent.X;
    const double V = (Flight.south - Map*.5 - Origin.Y)/Extent.Y;
    const double L = FMath::Max(0., U), T = FMath::Max(0., V);
    const double A = FMath::Min(1., U + Map/Extent.X) - L;
    const double B = FMath::Min(1., V + Map/Extent.Y) - T;
    if (A > 0 && B > 0)
      DrawTexture(Tile, X + S * (CX - 165 + (L - U) * Extent.X * K), Y + S * (CY - 165 + (T - V) * Extent.Y * K),
                  S * A * Extent.X * K, S * B * Extent.Y * K, L, T, A, B, FLinearColor::White, BLEND_Translucent);
  };
  for (int I=0; I<CatalogMaps.Num(); ++I)
    DrawLayer(CatalogMaps[I],MapBounds[I].Min, MapBounds[I].GetSize());
  DrawLayer(Chart, {-6144.,-6144.}, {12288.,12288.});
  const double X1 = CX + K * (Z.waypointEast - Flight.east), Y1 = CY + K * (Z.waypointSouth - Flight.south);
  Line(CX, CY, X1, Y1, FLinearColor(1, .18, .81), 2);
  Rect(X1 - 4, Y1 - 4, 8, 8, Gold);
  Text(FMath::Min(CX + 82, X1 + 8), Y1 - 8, FixName(C.waypoint), White, .99);
  const double Ax = CX - Flight.east * K, Ay = CY - Flight.south * K;
  if (FMath::Abs(Ax - CX) < 160 && FMath::Abs(Ay - CY) < 160)
  {
    const double Heading=FMath::DegreesToRadians(RunwayHeading);
    const double DX=FMath::Sin(Heading)*K*RunwayLength*.5, DY=-FMath::Cos(Heading)*K*RunwayLength*.5;
    Line(Ax-DX,Ay-DY,Ax+DX,Ay+DY,White,4);
  }
  const double a = FMath::DegreesToRadians(Flight.heading), u = FMath::Sin(a), v = -FMath::Cos(a);
  Line(CX - 11 * u, CY - 11 * v, CX + 14 * u, CY + 14 * v, Aqua, 3);
  Line(CX - 13 * v, CY + 13 * u, CX + 13 * v, CY - 13 * u, Aqua, 3);
  Line(CX - 10 * u - 6 * v, CY - 10 * v + 6 * u, CX - 10 * u + 6 * v, CY - 10 * v - 6 * u, Aqua, 2);

  return Map;
}

void AFlyingFlightHUD::DrawAnnunciator()
{
  const auto &Z = Systems;
  FString A;
  if (Z.stall > .51 && !Flight.wow)
    A = FMath::Abs(Z.spin) > .42 ? TEXT("SPIN") : TEXT("STALL");
  else if (Z.heat >= .9 || Z.derate > .05)
    A = TEXT("ENGINE  /  POWER LOSS");
  else if (Flight.running && Flight.rpm > 740 && Z.psi < 25)
    A = TEXT("OIL PRESSURE");
  else if (Flight.running && Z.volts > 0 && Z.amps < -.1)
    A = TEXT("DISCHARGE");
  else if (Z.left + Z.right < 12)
    A = TEXT("LOW FUEL");
  else if (Setup.faults)
    A = TEXT("FAULT   /   F7");
  else if (!Notice.IsEmpty())
    A = Notice;
  const bool Alert = !A.IsEmpty();
  if (!Alert)
    A = !RadioMessage.IsEmpty() ? RadioMessage
        : Z.ap == 2 ? FString::Printf(TEXT("AP   GPS   %s    /    %d M"), FixName(Setup.waypoint), Setup.altitude)
        : Z.ap == 1 ? FString::Printf(TEXT("AP   HDG   %03d    /    %d M"), Setup.heading, Setup.altitude)
                    : TEXT("F7   SYSTEMS     G   GPS     K   COM");
  const float S = DeckScale(Canvas->SizeX, Canvas->SizeY);
  if (bMovingMap)
  {
    const float Size = 227 * S, Left = Canvas->SizeX - (bExterior ? 369.f : 254.f) * S, Top = 126 * S;
    DrawRect(FLinearColor(.004, .012, .02, .94), Left - 6 * S, Top - 26 * S, Size + 12 * S, Size + 54 * S);
    auto Caption = [&](float Offset, FString Label) {
      DrawText(Label, FLinearColor(.55, .95, .89), Left + 3 * S, Top + Offset * S, GEngine->GetMediumFont(),
               .95 * S);
    };
    Caption(-22, Z.gps ? FString::Printf(TEXT("GPS   /   %s         N UP"), FixName(Setup.waypoint))
                       : FString(TEXT("GPS   /   NO SIGNAL")));
    if (Z.gps)
    {
      DrawChart(Left + Size / 2, Top + Size / 2, Size);
      Caption(233, FString::Printf(TEXT("%03.0f DEG    %.2f KM   %s"), Z.bearing, Z.distance * .001,
                                   Z.ap ? TEXT("AP") : TEXT("")));
    }
  }
  const float W = FMath::Max(250.f, A.Len() * 9.2f) * S;
  const float X = (Canvas->SizeX - W) * .5f, Y = (bExterior ? 83 : 92) * S;
  DrawRect(FLinearColor(.005, .014, .026, .81), X, Y, W, 26 * S);
  DrawText(A, Alert ? FLinearColor(1, .48, .12) : FLinearColor(.42, .85, .85), X + 11 * S, Y + 5 * S,
           GEngine->GetMediumFont(), .92f * S);
}

void AFlyingFlightHUD::DrawDeck()
{
  const float S = DeckScale(Canvas->SizeX, Canvas->SizeY);
  const float X = (Canvas->SizeX - 1080 * S) * .5f, Y = (Canvas->SizeY - 640 * S) * .5f;
  const FLinearColor Ink(.008, .018, .03, .976), Panel(.016, .039, .061), Aqua(.23, .94, .81),
      White(.86, .95, 1), Muted(.43, .64, .75), Gold(1, .55, .13), Select(.022, .14, .164);
  auto Rect = [&](float x, float y, float w, float h, FLinearColor c) {
    DrawRect(c, X + x * S, Y + y * S, w * S, h * S);
  };
  auto Text = [&](float x, float y, FString t, FLinearColor c, float k = 1.13f) {
    DrawText(t, c, X + x * S, Y + y * S, GEngine->GetMediumFont(), k * S);
  };
  auto Line = [&](double x, double y, double u, double v, FLinearColor c, float w = 1.5f) {
    DrawLine(X + x * S, Y + y * S, X + u * S, Y + v * S, c, w * S);
  };
  const auto &C = Setup;
  const auto &Z = Systems;
  auto On = [](auto b) { return b ? TEXT("ON") : TEXT("OFF"); };
  auto N = [](double v, const TCHAR *unit) { return FString::Printf(TEXT("%.0f %s"), v, unit); };
  auto ValueWithUnit = [](double v, const TCHAR *unit) { return FString::Printf(TEXT("%.1f %s"), v, unit); };
  auto Sw = [&](int bit) { return bool(Switches & (1u << bit)); };
  Rect(0, 0, 1080, 640, Ink);
  Rect(0, 0, 5, 45, Aqua);
  Text(23, 11, Departure.IsEmpty() ? TEXT("TRAINER   /   LKCTRE") : FlightLabel(), White, 1.34);
  Text(345, 13,
       FString::Printf(TEXT("%.0f KT      %.0f M MSL     %03.0f HDG      %.0f RPM"),
                       Flight.airspeed * 1.94384, Z.msl, Flight.heading, Flight.rpm),
       Aqua);
  Text(914, 13, TEXT("F7     CLOSE"), Muted);
  const TCHAR *Tabs[] = {TEXT("1    ENGINE  &  POWER"), TEXT("2    GPS   /   AP   /   COM"),
                         TEXT("3    LOAD  &  FUEL"), TEXT("4    FAILURES")};
  for (int I = 0; I < 4; I++)
  {
    Rect(270 * I, 48, 269, 46, SystemPage == I ? Select : Panel);
    Text(270 * I + 20, 61, Tabs[I], SystemPage == I ? Aqua : Muted);
    if (SystemPage == I)
      Rect(270 * I, 91, 269, 3, Aqua);
  }
  int Row = 0;
  auto Entry = [&](const TCHAR *Name, FString Value, bool Warn = false) {
    const int Top = 108 + 37 * Row;
    bool Focus = SystemRow == Row++;
    Rect(18, Top, 500, 35, Focus ? Select : Panel);
    Text(33, Top + 7, Name, Focus ? White : Muted);
    Text(293, Top + 7, TEXT("-"), Muted);
    Text(325, Top + 7, Value, Warn ? Gold : Aqua);
    Text(491, Top + 7, TEXT("+"), Muted);
  };
  Rect(537, 108, 523, 443, Panel);
  int R = 0;
  auto Info = [&](const TCHAR *Name, FString Value, bool Warn = false) {
    float Top = 126 + 34 * R++;
    Text(560, Top, Name, Muted);
    Text(831, Top, Value, Warn ? Gold : White, 1.22f);
  };
  if (SystemPage == 0)
  {
    Entry(TEXT("Cold & dark"), TEXT("SET"));
    Entry(TEXT("Battery master"), On(Sw(0)));
    Entry(TEXT("Alternator"), On(C.alternator));
    Entry(TEXT("Fuel selector"), Sw(2) ? Feed[C.selector] : TEXT("OFF"));
    Entry(TEXT("Mixture"), N(Mixture * 100, TEXT("%")));
    Entry(TEXT("Throttle"), N(Controls.throttle * 100, TEXT("%")));
    Entry(TEXT("Magnetos"), Controls.ignition ? Mags[C.magnetos] : TEXT("OFF"));
    Entry(TEXT("Start mode"), C.manual ? TEXT("MANUAL") : TEXT("ASSIST"));
    Entry(TEXT("Starter"), Z.starter ? TEXT("CRANK") : C.manual ? TEXT("HOLD  J") : TEXT("I   START"));
    Entry(TEXT("Avionics master"), On(C.avionics));
    Entry(TEXT("Parking brake"), On(Sw(3)));
    Entry(TEXT("Landing light"), On(Sw(19)));
    Info(TEXT("Engine"),
         Flight.running ? TEXT("RUNNING")
         : Z.starved    ? TEXT("NO FUEL")
                        : TEXT("STOPPED"),
         !Flight.running);
    Info(TEXT("Shaft power"), N(FMath::Max(0., Z.power), TEXT("HP")));
    Info(TEXT("Cylinder heads"), N(Z.cht, TEXT("C")), Z.cht > 240);
    Info(TEXT("Oil temp  /  pressure"), FString::Printf(TEXT("%.0f C    %.0f PSI"), Z.oil, Z.psi),
         Z.oil > 113 || (Flight.running && Z.psi < 25));
    Info(TEXT("Fuel flow"), ValueWithUnit(Z.flow, TEXT("L/H")));
    Info(TEXT("Battery  /  14 Ah"), ValueWithUnit(Z.ah, TEXT("Ah")), Z.ah < 3);
    Info(TEXT("Bus voltage"), ValueWithUnit(Z.volts, TEXT("V")), Z.volts < 21);
    Info(TEXT("Load  /  alternator"), FString::Printf(TEXT("%.1f   /   %.1f A"), Z.load, Z.alternator));
    Info(TEXT("Battery current"), FString::Printf(TEXT("%+.1f A"), Z.amps), Z.amps < -.1);
    Info(TEXT("Avionics bus"), On(Z.avionics));
    Info(TEXT("Power loss"), N(100 * Z.derate, TEXT("%")), Z.derate > .01);
    Info(TEXT("Actual flap travel"), N(100 * Z.flaps, TEXT("%")));
  }
  else if (SystemPage == 1)
  {
    Entry(TEXT("GPS receiver"), On(C.gps));
    Entry(TEXT("Direct to"), FixName(C.waypoint));
    Entry(TEXT("Autopilot"), Modes[C.ap], C.ap && !Z.ap);
    Entry(TEXT("Heading"), N(C.heading, TEXT("DEG")));
    Entry(TEXT("Altitude MSL"), N(C.altitude, TEXT("M")));
    Entry(TEXT("COM power"), On(C.radio));
    Entry(TEXT("Standby MHz"), Freq(C.standby));
    Entry(TEXT("Standby kHz"), Freq(C.standby));
    Entry(TEXT("X  Swap  /  active"), Freq(C.com));
    Entry(TEXT("Volume"), N(C.volume * 10, TEXT("%")));
    Entry(TEXT("Transmit"), TEXT("K    CALL"));
    Entry(TEXT("Standby preset"), C.standby == 118000   ? TEXT("WX")
                                  : C.standby == 123450 ? TEXT("LOCAL")
                                                        : TEXT("CUSTOM"));
    Text(556, 120, Z.gps ? TEXT("GPS     /     NORTH UP") : TEXT("GPS     /     NO SIGNAL"),
         Z.gps ? Aqua : Gold);
    Text(858, 120, Z.ap ? Modes[int(Z.ap)] : TEXT("AP   OFF"), Z.ap ? Aqua : Muted);
    if (Z.gps)
    {
      const double Map = DrawChart(X + 798 * S, Y + 320 * S, 330 * S);
      Text(548, 502,
           FString::Printf(TEXT("BRG %03.0f    %.2f KM     GS %.0f KT    /    %.1f KM"), Z.bearing,
                           Z.distance * .001, Flight.groundSpeed * 1.94384, Map * .001),
           White);
    }
  }
  else if (SystemPage == 2)
  {
    Entry(TEXT("Pilot"), N(C.pilot, TEXT("KG")));
    Entry(TEXT("Front passenger"), N(C.passenger, TEXT("KG")));
    Entry(TEXT("Rear passengers"), N(C.rear, TEXT("KG")));
    Entry(TEXT("Baggage"), N(C.bags, TEXT("KG")));
    Entry(TEXT("Refuel left"), N(C.left, TEXT("L")));
    Entry(TEXT("Refuel right"), N(C.right, TEXT("L")));
    Info(TEXT("Aircraft mass"), ValueWithUnit(Z.mass, TEXT("KG")));
    Info(TEXT("Remaining payload"), ValueWithUnit(2300 * TrainerKg - Z.mass, TEXT("KG")));
    Info(TEXT("CG station"), ValueWithUnit(Z.cg, TEXT("IN")), Z.cg > 47.3 || Z.cg < 35);
    Info(TEXT("CG lateral"), ValueWithUnit(Z.lateral, TEXT("IN")));
    Info(TEXT("Left tank"), ValueWithUnit(Z.left, TEXT("L")));
    Info(TEXT("Right tank"), ValueWithUnit(Z.right, TEXT("L")));
    Info(TEXT("Fuel flow"), ValueWithUnit(Z.flow, TEXT("L/H")));
    Info(TEXT("Thermal"), ValueWithUnit(Z.thermal, TEXT("M/S")));
    Info(TEXT("Terrain turbulence"), ValueWithUnit(Z.wake, TEXT("M/S")));
    Info(*(TEXT("Crosswind   RWY ") + Runway.Left(2)), ValueWithUnit(Z.crosswind, TEXT("M/S")));
    Info(TEXT("Alpha  /  beta"), FString::Printf(TEXT("%.1f   /   %.1f DEG"), Z.alpha, Z.beta));
    Info(TEXT("Touchdown  /  bounces"), FString::Printf(TEXT("%.1f M/S   /   %.0f"), Z.impact, Z.bounces));
  }
  else
  {
    const TCHAR *Names[] = {TEXT("Battery"),        TEXT("Alternator"),     TEXT("Avionics bus"),
                            TEXT("Left feed"),      TEXT("Right feed"),     TEXT("Oil pressure"),
                            TEXT("Engine cooling"), TEXT("Ignition"),       TEXT("GPS receiver"),
                            TEXT("COM receiver"),   TEXT("Autopilot servo")};
    for (int I = 0; I < 11; I++)
    {
      bool Fail = (C.faults & (1u << I)) != 0;
      Entry(Names[I], Fail ? TEXT("FAILED") : TEXT("OK"), Fail);
    }
    Info(TEXT("Injected faults"), N(FMath::CountBits(C.faults), TEXT("")));
    Info(TEXT("Battery remaining"), ValueWithUnit(Z.ah, TEXT("Ah")));
    Info(TEXT("Bus"), ValueWithUnit(Z.volts, TEXT("V")));
    Info(TEXT("Cylinder head"), ValueWithUnit(Z.cht, TEXT("C")), Z.cht > 240);
    Info(TEXT("Oil pressure"), N(Z.psi, TEXT("PSI")));
    Info(TEXT("Power loss"), N(100 * Z.derate, TEXT("%")));
    Info(TEXT("Fuel feed"), Z.starved ? TEXT("STARVED") : TEXT("OK"));
    Info(TEXT("GPS"), On(Z.gps));
    Info(TEXT("COM"), On(Z.com));
    Info(TEXT("Autopilot"), Modes[int(Z.ap)]);
  }
  const TCHAR *Tips[] = {
      TEXT("J   HOLD STARTER      I   IGNITION      B   BRAKE      W / S   THROTTLE"),
      TEXT("TRAINING CHANNELS     118.000  WX     /     123.450  LOCAL       Z  AP      SHIFT  FAST"),
      TEXT("Change load with engine stopped and aircraft stationary."),
      TEXT("Select a fault to enable or restore it. Allow a hot engine to cool.")};
  Text(24, 566,
       !Notice.IsEmpty()         ? Notice
       : !RadioMessage.IsEmpty() ? RadioMessage
                                 : FString(Tips[SystemPage]),
       !Notice.IsEmpty() ? Gold : Aqua);
  Text(24, 604,
       TEXT("1 - 4    PAGE          UP / DOWN    SELECT          LEFT / RIGHT    CHANGE          MOUSE     "
            "CLICK OR SCROLL"),
       Muted, 1.05);
  Line(Pointer.X, Pointer.Y, Pointer.X + 4, Pointer.Y + 14, White, 2);
  Line(Pointer.X, Pointer.Y, Pointer.X + 11, Pointer.Y + 9, White, 2);
}
