#include "FlyingFlightHUD.h"
#include "CanvasItem.h"
#include "Engine/Canvas.h"
#include "Engine/Engine.h"
#include "Engine/Font.h"
#include "GlobalRenderResources.h"

namespace
{
constexpr double Knots = 1.94384;
const FLinearColor Glass(.006f, .016f, .028f, .78f);
const FLinearColor Ink(.006f, .022f, .037f, .98f);
const FLinearColor Ice(.64f, .80f, .9f);
const FLinearColor White(.96f, .99f, 1.f);
const FLinearColor Mint(.16f, .96f, .81f);
const FLinearColor Gold(1.f, .61f, .10f);
const FLinearColor Track(.14f, .24f, .30f);

int Bearing(double Degrees)
{
  return (FMath::RoundToInt(Degrees) % 360 + 360) % 360;
}

// Degrees clockwise from the top of a dial, in screen coordinates.
FVector2D Radial(double Degrees)
{
  const double A = FMath::DegreesToRadians(Degrees);
  return {FMath::Sin(A), -FMath::Cos(A)};
}

struct FExteriorDisplay
{
  UCanvas &Surface;
  const double Scale, Width, Height;
  TArray<FCanvasUVTri> Geometry;

  explicit FExteriorDisplay(UCanvas &InCanvas)
      : Surface(InCanvas), Scale(FMath::Min(Surface.SizeX / 1280., Surface.SizeY / 720.)),
        Width(Surface.SizeX / Scale), Height(Surface.SizeY / Scale)
  {
    Geometry.Reserve(1300);
  }

  void Triangle(FVector2D A, FVector2D B, FVector2D C, FLinearColor Color)
  {
    auto &T = Geometry.AddDefaulted_GetRef();
    T.V0_Pos = A * Scale;
    T.V1_Pos = B * Scale;
    T.V2_Pos = C * Scale;
    T.V0_UV = T.V1_UV = T.V2_UV = FVector2D::ZeroVector;
    T.V0_Color = T.V1_Color = T.V2_Color = Color;
  }

  void Line(FVector2D A, FVector2D B, double Thickness, FLinearColor Color)
  {
    const FVector2D Delta = B - A;
    const FVector2D Offset = FVector2D(-Delta.Y, Delta.X).GetSafeNormal() * (.5 * Thickness);
    Triangle(A + Offset, A - Offset, B - Offset, Color);
    Triangle(A + Offset, B - Offset, B + Offset, Color);
  }

  // Draw all filled shapes in one batch. Labels are composited on top.
  void Rect(double X, double Y, double W, double H, FLinearColor Tint, double Radius = 0)
  {
    if (Radius <= 0)
    {
      Line({X, Y + H * .5}, {X + W, Y + H * .5}, H, Tint);
      return;
    }
    const FVector2D Center(X + W * .5, Y + H * .5);
    FVector2D Prev(X, Y + Radius);
    for (int I = 0; I < 4; ++I)
    {
      const FVector2D Corner(I == 0 || I == 3 ? X + Radius : X + W - Radius,
                             I < 2 ? Y + Radius : Y + H - Radius);
      for (int K = 0; K <= 5; ++K)
      {
        const auto Point = Corner + Radial(90 * I - 90 + 18 * K) * Radius;
        Triangle(Center, Prev, Point, Tint);
        Prev = Point;
      }
    }
    Triangle(Center, Prev, {X, Y + Radius}, Tint);
  }

  void Arc(FVector2D Center, double Radius, double Start, double End, double Thickness, FLinearColor Tint)
  {
    const int Count = FMath::CeilToInt(FMath::Abs(End - Start) / 5.);
    FVector2D Prev = Radial(Start);
    for (int I = 1; I <= Count; ++I)
    {
      const auto Next = Radial(Start + (End - Start) * I / Count);
      const auto A = Center + Prev * Radius, B = Center + Next * Radius;
      const auto C = B - Next * Thickness, D = A - Prev * Thickness;
      Triangle(A, B, C, Tint);
      if (Thickness < Radius)
        Triangle(A, C, D, Tint);
      Prev = Next;
    }
  }

  struct FLabel
  {
    FString Value;
    FVector2D Pos;
    int Size;
    FLinearColor Color;
  };
  TArray<FLabel, TInlineAllocator<64>> Labels;

  void Label(FString Value, double X, double Y, int Size, FLinearColor Tint = White)
  {
    Labels.Add({MoveTemp(Value), {X, Y}, Size, Tint});
  }

  void Paint()
  {
    FCanvasTriangleItem Shapes(Geometry[0], GWhiteTexture);
    Shapes.TriangleList = MoveTemp(Geometry);
    Shapes.BlendMode = SE_BLEND_Translucent;
    Surface.DrawItem(Shapes);
    for (const FLabel &L : Labels)
    {
      const int Size = FMath::Max(6, FMath::RoundToInt(.75 * L.Size * Scale));
      const FSlateFontInfo Font(GEngine->GetLargeFont(), Size, TEXT("Bold"));
      FCanvasTextStringViewItem Item(L.Pos * Scale, FStringView(L.Value), Font, L.Color);
      Item.bCentreX = Item.bCentreY = true;
      Surface.DrawItem(Item);
    }
  }

  void Compass(double Heading)
  {
    const double X = Width * .5;
    Rect(X - 201, 20, 402, 56, Glass, 10);
    for (int I = -9; I <= 9; ++I)
    {
      const int Mark = FMath::FloorToInt(Heading / 5.) * 5 + I * 5;
      const double DX = (Mark - Heading) * 4.5;
      if (FMath::Abs(DX) > 190)
        continue;
      const int HDG = Bearing(Mark);
      const bool Major = HDG % 10 == 0;
      const double H = Major ? 11 : 6;
      Rect(X + DX - 1, 69 - H, 2, H, Major ? Ice : Track);
      if (Major && FMath::Abs(DX) > 53 && FMath::Abs(DX) < 182)
      {
        static const TCHAR *Cardinals[] = {TEXT("N"), TEXT("E"), TEXT("S"), TEXT("W")};
        if (HDG % 90 == 0)
          Label(Cardinals[HDG / 90], X + DX, 40, 16, Mint);
        else
          Label(FString::Printf(TEXT("%03d"), HDG), X + DX, 40, 14, Ice);
      }
    }
    Rect(X - 40, 16, 80, 46, Ink, 7);
    Label(TEXT("HDG T"), X, 27, 11, Mint);
    Label(FString::Printf(TEXT("%03d\u00b0"), Bearing(Heading)), X, 46, 23);
    Triangle({X - 6, 62}, {X + 6, 62}, {X, 71}, Mint);
  }

  void Tape(bool Speed, double Value, double Secondary)
  {
    const int Sign = Speed ? 1 : -1;
    const double X = Speed ? 69. : Width - 69.;
    const double Y = Height * .46;
    constexpr double Step = 10.;
    constexpr double Spacing = 62.;
    Rect(X - 46, Y - 140, 92, 280, Glass, 10);
    Label(Speed ? TEXT("IAS   kt") : TEXT("AGL   m"), X, Y - 124, 15, Mint);
    Rect(X - 35, Y - 109, 70, 1, Track);
    Rect(X - 35, Y + 108, 70, 1, Track);
    for (int I = -14; I <= 14; ++I)
    {
      const int N = FMath::FloorToInt(Value * 5 / Step) + I;
      const double Mark = N * Step / 5;
      const double DY = (Value - Mark) * Spacing / Step;
      if (N < 0 || (!Speed && N == 0) || FMath::Abs(DY) > 100)
        continue;
      const bool Major = N % 5 == 0;
      const double Edge = X + Sign * 38;
      Line({Edge - Sign * (Major ? 15 : 7), Y + DY}, {Edge, Y + DY}, Major ? 2 : 1, Major ? Ice : Track);
      if (Major)
      {
        const double Distance = FMath::Abs(DY);
        const double Fade = FMath::Min((Distance - 28.) / 9., (100. - Distance) / 12.);
        if (Fade > 0)
          Label(FString::FromInt(FMath::RoundToInt(Mark)), X - Sign * 9, Y + DY, 16,
                Ice.CopyWithNewOpacity(FMath::Min(1., Fade)));
      }
    }
    // Keep the ground hatch visible just below the window when zero is behind the readout.
    const double Ground = FMath::Max(23., Value * Spacing / Step);
    if (!Speed && Ground < 99)
    {
      const auto Earth = FLinearColor(.72f, .42f, .16f, .6f);
      Rect(X - 34, Y + Ground, 68, 1.5, Earth);
      const double Depth = FMath::Min(10., 100. - Ground);
      for (int I = -30; I < 30; I += 10)
        Line({X + I, Y + Ground}, {X + I + Depth, Y + Ground + Depth}, 1.5, Earth);
    }
    Rect(X - 50, Y - 22, 100, 44, Ink, 5);
    Rect(X - 46, Y - 22, 92, 2, Mint);
    Rect(X - 46, Y + 20, 92, 2, Mint);
    Triangle({X + Sign * 49, Y - 10}, {X + Sign * 49, Y + 10}, {X + Sign * 60, Y}, Mint);
    const auto Readout =
        !Speed && Value < 99.95 ? FString::Printf(TEXT("%.1f"), Value) : FString::Printf(TEXT("%.0f"), Value);
    Label(Readout, X, Y, Readout.Len() > 4 ? 25 : 31);
    Label(Speed ? FString::Printf(TEXT("GS  %.0f"), Secondary)
                : FString::Printf(TEXT("MSL  %.0f"), Secondary),
          X, Y + 124, 14);
  }

  void Attitude(double Bank, double Pitch)
  {
    constexpr double R = 44;
    const FVector2D Center(Width * .5, Height - 74);
    const auto Along = Radial(90 - Bank), Down = Radial(180 - Bank);
    Rect(Center.X - 133, Center.Y - 31, 266, 62, Glass, 12);
    const auto Degrees = [](double Angle) {
      const int Value = FMath::RoundToInt(Angle);
      return Value ? FString::Printf(TEXT("%+d\u00b0"), Value) : FString(TEXT("0\u00b0"));
    };
    Label(TEXT("BANK"), Center.X - 94, Center.Y - 11, 12, Ice);
    Label(TEXT("PITCH"), Center.X + 94, Center.Y - 11, 12, Ice);
    Label(Degrees(Bank), Center.X - 94, Center.Y + 10, 19);
    Label(Degrees(Pitch), Center.X + 94, Center.Y + 10, 19);
    Arc(Center, 59, 0, 360, 59, Ink);
    Arc(Center, R, 0, 360, R, FLinearColor(.025f, .23f, .405f));

    // Clip the moving horizon to the circular instrument. A positive pitch
    // moves the earth down. Bank always follows the airframe, not the camera.
    const double Offset = FMath::Clamp(Pitch * 2., -R, R);
    const double Angle = FMath::RadiansToDegrees(FMath::Acos(Offset / R));
    const auto Horizon = Center + Down * Offset;
    const auto First = Center + Radial(180 - Bank - Angle) * R;
    auto Prev = First;
    for (int I = 1; I <= 64; ++I)
    {
      const auto Next = Center + Radial(180 - Bank - Angle + 2 * Angle * I / 64) * R;
      Triangle(Horizon, Prev, Next, FLinearColor(.265f, .126f, .055f));
      Prev = Next;
    }
    Line(First, Prev, 2, White);
    for (int I = -4; I <= 4; ++I)
    {
      const double DY = (Pitch - I * 5) * 2.;
      if (!I || FMath::Abs(DY) > R - 5)
        continue;
      const auto Mark = Center + Down * DY;
      const auto Half = Along * (I % 2 ? 6. : 12.);
      Line(Mark - Half, Mark + Half, 1.3, Ice);
    }
    for (int A : {-60, -45, -30, -20, -10, 0, 10, 20, 30, 45, 60})
      Line(Center + Radial(A) * 47., Center + Radial(A) * (A % 30 ? 51. : 55.), 1.8, Ice);
    const auto Pointer = Center - Down * R;
    Triangle(Pointer, Pointer - Down * 10. + Along * 4., Pointer - Down * 10. - Along * 4., Mint);
    for (int Pass = 0; Pass < 2; ++Pass)
    {
      const auto Tint = Pass ? Gold : Ink;
      const double Thick = Pass ? 3. : 6.;
      for (int S : {-1, 1})
      {
        const auto Wing = Center + FVector2D(S * 15, 0);
        Line(Center + FVector2D(S * 36, 0), Wing, Thick, Tint);
        Line(Wing, Wing + FVector2D(0, 7), Thick, Tint);
      }
      Arc(Center, Thick * .75, 0, 360, Thick * .75, Tint);
    }
  }

  void Bar(double X, double Y, FString Name, double Value, bool Bipolar = false)
  {
    Label(MoveTemp(Name), X + 21, Y, 13, Ice);
    const int Percent = FMath::RoundToInt(100 * Value);
    Label(Bipolar && Percent > 0 ? FString::Printf(TEXT("+%d%%"), Percent)
                                 : FString::Printf(TEXT("%d%%"), Percent),
          X + 101, Y, 15);
    Rect(X, Y + 13, 124, 4, Track);
    const double Start = Bipolar ? 62 : 0;
    const double Span = (124 - Start) * FMath::Clamp(Value, Bipolar ? -1. : 0., 1.);
    Rect(X + Start, Y + 13, Span, 4, Mint);
    if (Bipolar)
      Rect(X + 61, Y + 10, 2, 10, White);
  }

  void Dial(FVector2D Center, double Value, bool Vertical)
  {
    const double Start = Vertical ? -90. : -135.;
    const double End = Vertical ? 90. : 135.;
    const double Zero = Vertical ? 0. : Start;
    const double Angle = FMath::Clamp(Vertical ? Value * 9. : Zero + Value * 270. / 3000., Start, End);
    Arc(Center, 43, Start, End, 4, Track);
    Arc(Center, 43, Zero, Angle, 4, Mint);
    for (int I = 0; I <= 12; ++I)
    {
      const auto Tick = Radial(Start + (End - Start) * I / 12);
      Line(Center + Tick * 33., Center + Tick * (I % 2 ? 35. : 37.), 1.5, Ice);
    }
    const auto Tip = Center + Radial(Angle) * 41.;
    Arc(Tip, 3.8, 0, 360, 3.8, White);
    if (Vertical)
    {
      Label(FMath::Abs(Value) < .05 ? FString(TEXT("0.0")) : FString::Printf(TEXT("%+.1f"), Value), Center.X,
            Center.Y, 21);
      Label(TEXT("V/S  m/s"), Center.X, Center.Y + 24, 13, Ice);
    }
    else
    {
      Label(FString::Printf(TEXT("%.0f"), Value), Center.X, Center.Y - 1, 21);
      Label(TEXT("RPM"), Center.X, Center.Y + 20, 13, Ice);
    }
  }

  void PowerAndControls(const FlightState &State, const FlightInput &Input, double Mixture)
  {
    const double Y = Height - 72;
    Rect(22, Y - 51, 260, 102, Glass, 12);
    Rect(Width - 282, Y - 51, 260, 102, Glass, 12);
    Dial({78, Y}, State.rpm, false);
    Bar(140, Y - 27, TEXT("THR"), Input.throttle);
    Bar(140, Y + 13, TEXT("MIX"), Mixture);
    Dial({Width - 78, Y}, State.vertical, true);
    Bar(Width - 264, Y - 27, TEXT("FLAPS"), Input.flaps);
    Bar(Width - 264, Y + 13, TEXT("TRIM"), Input.trim, true);
  }

  void Conditions(const FString &Location, const FString &Status, const FString &Sky, const FlightWeather &Weather,
                  const FString &Time, const FString &Rate)
  {
    Rect(22, 20, 298, 56, Glass, 10);
    Rect(220, 31, 1, 34, Track);
    Label(TEXT("LOCAL   ") + Rate, 270, 37, 11, Ice);
    Label(Time, 270, 57, 18);
    for (int S : {-1, 1})
      Line({48. + S * 12, 61}, {48. + S * 6, 35}, 2.5, Mint);
    for (int I = 0; I < 3; ++I)
      Rect(47, 36 + 9 * I, 2, 5, White);
    Label(Location, 140, 37, 13, Ice);
    Label(Status, 140, 57, 16, Status == TEXT("FLIGHT") ? Mint : White);

    const double Speed = FMath::Sqrt(FMath::Square(Weather.wind[0]) + FMath::Square(Weather.wind[1])) * Knots;
    const int From = Bearing(FMath::RadiansToDegrees(FMath::Atan2(-Weather.wind[1], -Weather.wind[0])));
    Rect(Width - 320, 20, 298, 56, Glass, 10);
    Rect(Width - 224, 31, 1, 34, Track);
    Rect(Width - 105, 31, 1, 34, Track);
    Label(TEXT("WX"), Width - 284, 37, 12, Ice);
    Rect(Width - 267, 29, 17, 16, Track, 3);
    Label(TEXT("F6"), Width - 258.5, 37, 11);
    Label(Sky, Width - 272, 57, 14, Mint);
    Label(TEXT("WIND"), Width - 165, 37, 12, Ice);
    Label(Speed < .5 ? FString(TEXT("CALM")) : FString::Printf(TEXT("%03d\u00b0  %.0f kt"), From, Speed),
          Width - 165, 57, 15);
    Label(TEXT("VIS"), Width - 63, 37, 12, Ice);
    Label(Weather.visibility < 1000 ? FString::Printf(TEXT("%.0f m"), Weather.visibility)
                                    : FString::Printf(TEXT("%.1f km"), Weather.visibility * .001),
          Width - 63, 57, 15);
  }
};
} // namespace

void AFlyingFlightHUD::DrawExterior()
{
  if (Canvas->SizeX <= 0 || Canvas->SizeY <= 0)
    return;
  FExteriorDisplay Display(*Canvas);
  Display.Compass(Flight.heading);
  Display.Conditions(FlightLabel(), Status, Sky, Weather, LocalTime, TimeRate);
  Display.Tape(true, Flight.airspeed * Knots, Flight.groundSpeed * Knots);
  Display.Tape(false, Flight.agl, AltitudeMsl);
  Display.Attitude(Flight.roll, Flight.pitch);
  Display.PowerAndControls(Flight, Controls, Mixture);
  Display.Paint();
}
