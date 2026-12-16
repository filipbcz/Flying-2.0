#include "FlyingFlightHUD.h"
#include "RegionalFlight.h"
#include "Engine/Canvas.h"
#include "Engine/Engine.h"
#include "GameFramework/PlayerController.h"

void FRegionalFlight::ChooseSky(FlightSky Next)
{
  const auto Previous = Climate;
  Sky = Next;
  Climate = FlightPresets[int(Sky)];
  Climate.detail = Previous.detail;
  Climate.evolving = Previous.evolving;
  if (Sky != FlightSky::Snow)
    Climate.season = Previous.season;
}

void FRegionalFlight::Conditions(APlayerController &PC)
{
  auto Press = [&](FKey Key) { return PC.WasInputKeyJustPressed(Key); };
  if (Press(EKeys::F6))
    WeatherRow = WeatherRow < 0 ? 0 : -1;
  if (Press(EKeys::P))
  {
    Climate.evolving = 0;
    if (Sky == FlightSky::Snow)
      Climate.season = 1;
    ChooseSky(int(Sky) >= 3 ? FlightSky::Clear : FlightSky(int(Sky) + 1));
  }
  if (WeatherRow < 0)
    return;
  if (Press(EKeys::Enter))
  {
    WeatherRow = -1;
    return;
  }
  if (Press(EKeys::Up))
    WeatherRow = (WeatherRow + 9) % 10;
  if (Press(EKeys::Down))
    WeatherRow = (WeatherRow + 1) % 10;
  const int D = int(Press(EKeys::Right) || Press(EKeys::MouseScrollUp)) -
                int(Press(EKeys::Left) || Press(EKeys::MouseScrollDown));
  if (!D)
    return;
  auto &C = Climate;
  if (WeatherRow < 7)
  {
    C.evolving = 0;
    C.manual = WeatherRow != 0;
  }
  switch (WeatherRow)
  {
  case 0:
    if (Sky == FlightSky::Snow)
      C.season = 1;
    ChooseSky(FlightSky((int(Sky) + D + int(FlightSky::Count)) % int(FlightSky::Count)));
    break;
  case 1:
    C.speed = FMath::Clamp(C.speed + D, 0, 18);
    break;
  case 2:
    C.direction = (C.direction + 36 + D) % 36;
    break;
  case 3:
    C.cover = FMath::Clamp(C.cover + D * 10, 0, 100);
    break;
  case 4:
    C.base = FMath::Clamp(C.base + D * 2, 10, 80);
    break;
  case 5:
    C.precip = FMath::Clamp(C.precip + D, 0, 25);
    break;
  case 6:
    C.range = FMath::Clamp(C.range + D * ((C.range > 20 || (C.range == 20 && D > 0)) ? 10 : 1), 1, 160);
    break;
  case 7:
    C.season = (C.season + 4 + D) % 4;
    if (Sky == FlightSky::Snow && C.season != 3)
      ChooseSky(FlightSky::Rain);
    break;
  case 8:
    C.evolving ^= 1;
    NextWeather = Steps + 240 * 90;
    break;
  case 9:
    C.detail ^= 1;
    break;
  }
}

void AFlyingFlightHUD::DrawConditions()
{
  const auto &C = Climate;
  const float S = FMath::Min(Canvas->SizeY / 720.f, Canvas->SizeX / 1280.f);
  const float X = Canvas->SizeX - 426 * S, Y = (Canvas->SizeY - 490 * S) * .5f;
  const FLinearColor Ink(.008, .017, .031, .96), Teal(.27, .91, .79), Ice(.64, .77, .84), White(1, 1, 1);
  auto Rect = [&](float x, float y, float w, float h, FLinearColor c) {
    DrawRect(c, X + x * S, Y + y * S, w * S, h * S);
  };
  auto Txt = [&](float x, float y, FString t, FLinearColor c, float f = 1.0f) {
    DrawText(t, c, X + x * S, Y + y * S, GEngine->GetMediumFont(), S * f);
  };
  Rect(0, 0, 398, 490, Ink);
  Rect(0, 0, 398, 3, Teal);
  Txt(20, 17, TEXT("WEATHER"), White, 1.42);
  Txt(291, 21, TEXT("F6   CLOSE"), Teal, .92);
  Txt(20, 48, C.manual ? TEXT("CUSTOM    /    LOCAL") : TEXT("LKCTRE    /    LOCAL"), Ice, .88);
  const TCHAR *Names[] = {TEXT("Preset"),          TEXT("Wind speed"),
                          TEXT("Wind from"),       TEXT("Cloud cover"),
                          TEXT("Cloud base MSL"),  C.season == 3 ? TEXT("Snow") : TEXT("Rain"),
                          TEXT("Visibility"),      TEXT("Season"),
                          TEXT("Weather changes"), TEXT("Effects")};
  const TCHAR *Seasons[] = {TEXT("SPRING"), TEXT("SUMMER"), TEXT("AUTUMN"), TEXT("WINTER")};
  const FString Values[] = {Sky,
                            FString::Printf(TEXT("%d m/s"), C.speed),
                            FString::Printf(TEXT("%03d deg"), C.direction * 10),
                            FString::Printf(TEXT("%d %%"), C.cover),
                            FString::Printf(TEXT("%d m"), C.base * 50),
                            FString::Printf(TEXT("%d mm/h"), C.precip),
                            FString::Printf(TEXT("%.2f km"), C.range * .25),
                            Seasons[C.season],
                            C.evolving ? TEXT("AUTO") : TEXT("MANUAL"),
                            C.detail ? TEXT("HIGH") : TEXT("ECO")};
  for (int I = 0; I < 10; ++I)
  {
    float Top = 76 + I * 35;
    bool Hot = WeatherRow == I;
    if (Hot)
    {
      Rect(9, Top, 380, 34, FLinearColor(.025, .135, .153));
      Rect(9, Top, 3, 34, Teal);
      Txt(217, Top + 7, TEXT("<"), Teal);
      Txt(366, Top + 7, TEXT(">"), Teal);
    }
    Txt(21, Top + 7, Names[I], Hot ? White : Ice, 1.08);
    Txt(241, Top + 7, Values[I], Hot ? Teal : White, 1.08);
  }
  Rect(20, 434, 358, 1, FLinearColor(.09, .15, .19));
  Txt(20, 452, TEXT("UP / DOWN    Select      LEFT / RIGHT    Adjust"), Ice, .94);
}
