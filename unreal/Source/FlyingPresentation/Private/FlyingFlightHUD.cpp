#include "FlyingFlightHUD.h"
#include "Engine/Canvas.h"
#include "Engine/Engine.h"

void AFlyingFlightHUD::DrawHUD()
{
  Super::DrawHUD();
  if (!Canvas || Status.IsEmpty())
    return;
  const float Scale = FMath::Clamp(Canvas->SizeX / 1280.f, .65f, 1.65f);
  const float X = 24 * Scale;
  const float Y = 24 * Scale;
  const FLinearColor Background(.008f, .016f, .025f, .84f);
  const FLinearColor Aqua(.31f, .92f, .85f);
  if (SystemPage >= 0)
  {
    DrawDeck();
    return;
  }
  if (WeatherRow >= 0)
  {
    DrawConditions();
    return;
  }
  if (PanelActive)
  {
    // Present the live render target after temporal AA, so a change of page
    // or a new numerical value never blends with the previous frame.
    if (auto *Texture = PanelTexture.Get())
    {
      for (int I = 0; I < 2; ++I)
      {
        const auto Min = Screens[I].Min, Extent = Screens[I].GetSize();
        DrawTexture(Texture, Min.X, Min.Y, Extent.X, Extent.Y, I * .5f, 0, .5f, 1.f, FLinearColor::White,
                    BLEND_Opaque);
      }
    }
    const float S = FMath::Min(Canvas->SizeX / 1280.f, Canvas->SizeY / 720.f);
    const FLinearColor Ink(.008f, .016f, .025f, .94f);
    const FLinearColor Mark = PanelHeld ? FLinearColor(1.f, .67f, .18f) : Aqua;
    for (int I = 0; I < UE_ARRAY_COUNT(SwitchLamps); ++I)
    {
      const FVector2D Point = SwitchLamps[I];
      const FLinearColor Light = SwitchStatus[I] == 1   ? Aqua
                                 : SwitchStatus[I] == 2 ? FLinearColor(1.f, .49f, .11f)
                                                        : FLinearColor(.07f, .09f, .1f);
      DrawRect(Ink, Point.X - 6 * S, Point.Y - 2.5 * S, 12 * S, 5 * S);
      DrawRect(Light, Point.X - 5 * S, Point.Y - 1.5 * S, 10 * S, 3 * S);
    }
    const float Bottom = Canvas->SizeY - 40 * S;
    DrawRect(Ink, 0, Bottom, Canvas->SizeX, 40 * S);
    DrawRect(Mark, 0, Bottom, 4 * S, 40 * S);
    DrawText(PanelHint, FLinearColor::White, 20 * S, Bottom + 10 * S, GEngine->GetMediumFont(), 1.18 * S);
    DrawText(PanelAction, Mark, Canvas->SizeX - 454 * S, Bottom + 10 * S, GEngine->GetMediumFont(), 1.1 * S);
    DrawText(TEXT("RMB    RETURN TO FLIGHT"), FLinearColor::White, Canvas->SizeX - 224 * S, Bottom + 10 * S,
             GEngine->GetMediumFont(), 1.1 * S);
    if (PanelRadius.X > 0)
    {
      const FVector2D A = PanelTarget - PanelRadius, B = PanelRadius * 2.;
      DrawRect(FLinearColor(Mark.R, Mark.G, Mark.B, .12f), A.X, A.Y, B.X, B.Y);
      for (int XSign : {-1, 1})
        for (int YSign : {-1, 1})
        {
          FVector2D Corner = PanelTarget + FVector2D(XSign * PanelRadius.X, YSign * PanelRadius.Y);
          DrawLine(Corner.X, Corner.Y, Corner.X - XSign * 6 * S, Corner.Y, Mark, 1.5 * S);
          DrawLine(Corner.X, Corner.Y, Corner.X, Corner.Y - YSign * 6 * S, Mark, 1.5 * S);
        }
    }
    const float CX = PanelCursor.X, CY = PanelCursor.Y;
    for (int Pass = 0; Pass < 2; ++Pass)
    {
      const FLinearColor Tint = Pass ? FLinearColor::White : Ink;
      const float Width = (Pass ? 1.7 : 4.) * S;
      DrawLine(CX, CY, CX + 5 * S, CY + 15 * S, Tint, Width);
      DrawLine(CX, CY, CX + 13 * S, CY + 9 * S, Tint, Width);
      DrawLine(CX + 5 * S, CY + 15 * S, CX + 13 * S, CY + 9 * S, Tint, Width);
    }
    return;
  }
  if (!bShow)
    return;
  DrawAnnunciator();
  if (bExterior)
  {
    DrawExterior();
    return;
  }
  DrawRect(Background, X, Y, 1160 * Scale, 62 * Scale);
  DrawRect(Aqua, X, Y, 3 * Scale, 62 * Scale);
  auto Label = [&](const FString &Text, float Left, float Top, const FLinearColor &Color, float Size) {
    DrawText(Text, Color, X + Left * Scale, Y + Top * Scale, GEngine->GetMediumFont(), Size * Scale);
  };
  Label(Departure.IsEmpty() ? TEXT("LKCTRE   /   15") : *FlightLabel(), 16, 9, Aqua, .96f);
  Label(Status, 16, 30, FLinearColor::White, 1.04f);
  Label(TEXT("T    ") + TimeRate, 1066, 9, Aqua, .93f);
  Label(LocalTime, 1066, 27, FLinearColor::White, 1.32f);
  Label(TEXT("P / F6   WX"), 811, 9, Aqua, .96f);
  Label(Sky, 811, 30, FLinearColor::White, 1.04f);
  Label(TEXT("WIND   /   VIS"), 909, 9, FLinearColor(.58f, .72f, .81f), .92f);
  Label(Wind, 909, 30, FLinearColor::White, 1.04f);
  const TCHAR *Titles[] = {TEXT("IAS   kt"), TEXT("AGL   m"), TEXT("V/S   m/s"), TEXT("HDG   true"),
                           TEXT("RPM"),      TEXT("POWER"),   TEXT("FLAPS")};
  for (int32 I = 0; I < 7; ++I)
  {
    const float Left = 163.f + I * 91.f;
    Label(Titles[I], Left, 9, FLinearColor(.58f, .72f, .81f), .92f);
    Label(Numbers[I], Left, 27, FLinearColor::White, 1.38f);
  }
}
