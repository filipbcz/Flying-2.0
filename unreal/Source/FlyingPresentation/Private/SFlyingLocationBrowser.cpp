#include "SFlyingLocationBrowser.h"
#include "FlightDataPaths.h"
#include "Rendering/DrawElements.h"
#include "Brushes/SlateDynamicImageBrush.h"
#include "Styling/CoreStyle.h"
#include "Widgets/Input/SButton.h"
#include "Widgets/Input/SEditableTextBox.h"
#include "Widgets/Layout/SBorder.h"
#include "Widgets/Layout/SBox.h"
#include "Widgets/Layout/SScrollBox.h"
#include "Widgets/SBoxPanel.h"
#include "Widgets/Text/STextBlock.h"

using namespace flying::locations;
bool CanUseTrainer(const Location& Airport)
{
#if WITH_EDITOR
  return !Airport.scene.empty() &&
         FPaths::FileExists(FlyingData::LibraryRoot() / TEXT("Shared/trainer.bin")) &&
         FPaths::FileExists(FPaths::ProjectDir() / TEXT("../.forgemind-tmp/jsb/flight/Release/FlyingFlight.dll")) &&
         FPackageName::DoesPackageExist(TEXT("/Game/Flying/FlightLibrary/Flight/M_FlightSeasonGround"));
#else
  return false;
#endif
}

namespace
{
const FLinearColor Background(.009f, .019f, .033f);
const FLinearColor Panel(.018f, .036f, .056f);
const FLinearColor Surface(.04f, .071f, .10f);
const FLinearColor Accent(.21f, .86f, .67f);
const FLinearColor Muted(.55f, .68f, .75f);
const FLinearColor Amber(1.f, .61f, .22f);
const FSlateBrush* White() { return FCoreStyle::Get().GetBrush("WhiteBrush"); }
FSlateFontInfo Font(int32 Size, bool Bold = false)
{
  return FCoreStyle::GetDefaultFontStyle(Bold ? "Bold" : "Regular", Size);
}
FString String(const std::string& Value) { return UTF8_TO_TCHAR(Value.c_str()); }

TSharedRef<STextBlock> Label(const FString& Value, int32 Size = 12, FLinearColor Color = Muted, bool Bold = false)
{
  return SNew(STextBlock).Text(FText::FromString(Value)).Font(Font(Size, Bold))
    .ColorAndOpacity(Color).AutoWrapText(true);
}

TSharedRef<SWidget> Button(const FString& Value, TFunction<void()> Action, bool Active = false)
{
  return SNew(SButton).Tag(FName(*Value)).ButtonStyle(&FCoreStyle::Get().GetWidgetStyle<FButtonStyle>("NoBorder"))
    .Cursor(EMouseCursor::Hand).ContentPadding(0).OnClicked_Lambda([Action = MoveTemp(Action)] {
      Action();
      return FReply::Handled();
    })
    [
      SNew(SBorder).BorderImage(White()).Padding(FMargin(13, 11)).BorderBackgroundColor(Active ? Accent : Surface)
      [ Label(Value, 12, Active ? Background : FLinearColor::White, true) ]
    ];
}
FString Fold(FString Value)
{
  Value.ToLowerInline();
  const FString Capitals = TEXT("ÁČĎÉĚÍŇÓŘŠŤÚŮÝŽ");
  const FString Accents = TEXT("áčďéěíňóřšťúůýž");
  const FString Base = TEXT("acdeeinorstuuyz");
  for (TCHAR& Letter : Value)
  {
    int32 Index;
    if (Accents.FindChar(Letter, Index) || Capitals.FindChar(Letter, Index)) Letter = Base[Index];
  }
  return Value;
}
}

bool FLocationView::Visible(int32 Index) const
{
  const auto& Item = Catalog->locations[Index];
  if ((bFly ? !bChooseTarget : bInstalledOnly) && Item.starts.empty()) return false;
  if (bChooseTarget && Selected == Index) return false;
  return Query.IsEmpty() || Fold(String(Item.name + " " + Item.id)).Contains(Fold(Query));
}

Plan FLocationView::Plan() const
{
  if (!Catalog || Selected < 0) return {};
  const auto& Item = Catalog->locations[Selected];
  if (Destination < 0 || Item.starts.empty()) return Catalog->plan(Item);
  const auto& Point = Item.starts[Start];
  return Catalog->plan(Item, &Catalog->locations[Destination], Position{Point.longitude_deg, Point.latitude_deg});
}

// The chart stays usable before any imagery is installed. Positions and cell edges share one projection.
class SLocationChart final : public SLeafWidget
{
public:
  SLATE_BEGIN_ARGS(SLocationChart) {}
    SLATE_ARGUMENT(TSharedPtr<FLocationView>, Model)
    SLATE_EVENT(TDelegate<void(int32)>, OnPick)
  SLATE_END_ARGS()
  void Construct(const FArguments& Args)
  {
    Model = Args._Model;
    Pick = Args._OnPick;
    SetClipping(EWidgetClipping::ClipToBounds);
  }
  void LoadPreviews()
  {
    if (!Model->Catalog) return;
    const auto& Data = *Model->Catalog;
    for (const auto& [Key, Area] : Data.packages)
    {
      if (Previews.contains(Key)) continue;
      FPreview Preview;
      for (auto [X, Y] : Area.cells)
      {
        Preview.Min.X = FMath::Min(Preview.Min.X, X);
        Preview.Min.Y = FMath::Min(Preview.Min.Y, Y);
        Preview.Max.X = FMath::Max(Preview.Max.X, X+1);
        Preview.Max.Y = FMath::Max(Preview.Max.Y, Y+1);
      }
      const auto Path = Data.source.parent_path() / "previews" / Key;
      TArray<uint8> Pixels;
      const FIntPoint Size = (Preview.Max-Preview.Min)*32;
      if (FFileHelper::LoadFileToArray(Pixels, Path.c_str()) && Pixels.Num() == int64(Size.X)*Size.Y*4)
      {
        Preview.Image = FSlateDynamicImageBrush::CreateWithImageData(
          FName(*String(Key)), FVector2f(Size.X,Size.Y), Pixels);
        Previews.emplace(Key,MoveTemp(Preview));
      }
    }
  }
  void Focus(bool Overview = false)
  {
    if (Overview || Model->Selected < 0) { Center = {15.45, 49.8}; Width = 8.6; }
    else
    {
      Center = Model->Catalog->locations[Model->Selected].point;
      Width = .235;
      if (Model->Destination >= 0)
      {
        const auto B = Model->Catalog->locations[Model->Destination].point;
        Width = FMath::Max(Width,.12+FMath::Max(FMath::Abs(B.lon-Center.lon),FMath::Abs(B.lat-Center.lat)*2.1));
        Center = {(Center.lon+B.lon)/2, (Center.lat+B.lat)/2};
      }
    }
    Invalidate(EInvalidateWidgetReason::Paint);
  }
  FVector2D ComputeDesiredSize(float) const override { return {260, 260}; }

  FReply OnMouseButtonDown(const FGeometry& G, const FPointerEvent& E) override
  {
    if (E.GetEffectingButton() != EKeys::LeftMouseButton) return FReply::Unhandled();
    const auto Mouse = G.AbsoluteToLocal(E.GetScreenSpacePosition());
    if (Model->Catalog)
    {
      for (int32 I=0; I<static_cast<int32>(Model->Catalog->locations.size()); ++I)
      {
        const auto P = Project(G, Model->Catalog->locations[I].point);
        if (Model->Visible(I) && FMath::Abs(Mouse.Y-P.Y) < 16 && Mouse.X >= P.X-14 && Mouse.X < P.X + ((Width > 1.4 && I!=Model->Selected && I!=Model->Destination) ? 10 : 88))
        {
          Pick.ExecuteIfBound(I);
          return FReply::Handled();
        }
      }
    }
    Last = Mouse;
    return FReply::Handled().CaptureMouse(SharedThis(this));
  }
  FReply OnMouseButtonUp(const FGeometry&, const FPointerEvent&) override
  {
    return FReply::Handled().ReleaseMouseCapture();
  }
  FReply OnMouseMove(const FGeometry& G, const FPointerEvent& E) override
  {
    if (!HasMouseCapture()) return FReply::Unhandled();
    const auto Mouse = G.AbsoluteToLocal(E.GetScreenSpacePosition());
    Center.lon -= (Mouse.X-Last.X)/Scale(G);
    Center.lat += (Mouse.Y-Last.Y)*.645/Scale(G);
    Last = Mouse;
    Invalidate(EInvalidateWidgetReason::Paint);
    return FReply::Handled();
  }
  FReply OnMouseWheel(const FGeometry& G, const FPointerEvent& E) override
  {
    const auto Offset = G.AbsoluteToLocal(E.GetScreenSpacePosition()) - G.GetLocalSize()*.5;
    const double Old = Scale(G);
    Width = FMath::Clamp(Width*FMath::Pow(.72, E.GetWheelDelta()), .035, 10.);
    Center.lon += Offset.X*(1/Old-1/Scale(G));
    Center.lat -= Offset.Y*.645*(1/Old-1/Scale(G));
    Invalidate(EInvalidateWidgetReason::Paint);
    return FReply::Handled();
  }

  int32 OnPaint(const FPaintArgs&, const FGeometry& G, const FSlateRect&, FSlateWindowElementList& Out,
                int32 Layer, const FWidgetStyle&, bool) const override
  {
    const auto Size = FVector2f(G.GetLocalSize());
    const auto Box = [&](int32 Z, FVector2f P, FVector2f Extent, FLinearColor Color) {
      FSlateDrawElement::MakeBox(Out, Layer+Z, G.ToPaintGeometry(Extent, FSlateLayoutTransform(P)),
        White(), ESlateDrawEffect::None, Color);
    };
    const auto Text = [&](FVector2f P, const FString& Value, FLinearColor Color) {
      FSlateDrawElement::MakeText(Out, Layer+6, G.ToPaintGeometry(FVector2f(180, 22), FSlateLayoutTransform(P)),
        Value, Font(11, true), ESlateDrawEffect::None, Color);
    };
    const auto Line = [&](TArray<FVector2f> Points, FLinearColor Color, float Thickness) {
      FSlateDrawElement::MakeLines(Out, Layer+3, G.ToPaintGeometry(), MoveTemp(Points), ESlateDrawEffect::None,
                                  Color, true, Thickness);
    };
    Box(0, {0,0}, Size, FLinearColor(.025f,.055f,.077f));
    const double Step = Width > 3 ? 1 : Width > .5 ? .1 : .025;
    const FLinearColor Grid(.043f,.084f,.11f);
    for (double X = FMath::FloorToDouble((Center.lon-Width)/Step)*Step; X<Center.lon+Width; X+=Step)
      Box(1, {Project(G,{X,Center.lat}).X,0}, {1,Size.Y}, Grid);
    for (double Y = FMath::FloorToDouble((Center.lat-Width)/Step)*Step; Y<Center.lat+Width; Y+=Step)
      Box(1, {0,Project(G,{Center.lon,Y}).Y}, {Size.X,1}, Grid);

    if (Width > 1)
    {
      // Schematic outline for the national overview.
      const Position Border[] = {{12.1,50.25},{12.3,50.32},{12.56,50.4},{13.02,50.5},{13.6,50.7},
        {14.02,50.81},{14.32,50.88},{14.3,51.05},{14.62,50.95},{14.84,50.87},{15.03,51.01},
        {15.36,50.78},{15.74,50.74},{16.08,50.61},{16.23,50.65},{16.45,50.55},{16.23,50.41},
        {16.68,50.1},{16.89,50.21},{17.02,50.39},{17.4,50.26},{17.72,50.32},{17.81,50.02},
        {18.2,49.94},{18.56,49.89},{18.86,49.53},{18.44,49.47},{18.14,49.27},{18.1,49.05},
        {17.62,48.86},{17.18,48.87},{16.94,48.62},{16.66,48.8},{16.02,48.76},{15.28,48.99},
        {14.99,48.98},{14.7,48.6},{14.34,48.55},{13.83,48.78},{13.36,49.04},{12.7,49.36},
        {12.4,49.72},{12.55,49.98},{12.1,50.25}};
      TArray<FVector2f> Outline;
      for (auto P : Border) Outline.Add(Project(G, P));
      Line(MoveTemp(Outline), Muted, 1.5f);
      Text(Project(G,{14.42,50.08}),TEXT("Praha"),Muted);
      Text(Project(G,{16.61,49.2}),TEXT("Brno"),Muted);
      Text(Project(G,{18.26,49.82}),TEXT("Ostrava"),Muted);
    }
    if (Model->Catalog)
    {
      const auto& Data = *Model->Catalog;
      const auto Request = Model->Plan();
      const FVector2f TileSize(Scale(G)/columns, Scale(G)/(.645*rows));
      for (const auto& [Id, Preview] : Previews)
      {
        if (!Preview.Image) continue;
        const auto P = Project(G,{double(Preview.Min.X)/columns,double(Preview.Max.Y)/rows});
        const auto Extent = Preview.Max-Preview.Min;
        FSlateDrawElement::MakeBox(Out, Layer+1, G.ToPaintGeometry(
          TileSize*FVector2f(Extent.X,Extent.Y), FSlateLayoutTransform(P)),
          Preview.Image.Get(), ESlateDrawEffect::None, FLinearColor::White);
      }
      for (const auto& CellId : Data.installed)
      {
        const auto [X,Y] = CellId;
        const auto P = Project(G,{double(X)/columns,double(Y+1)/rows});
        if (P.X > Size.X || P.Y > Size.Y || P.X < -TileSize.X || P.Y < -TileSize.Y) continue;
        Box(2,P,TileSize,FLinearColor(.01f,.51f,.35f,.34f));
      }
      for (const auto& CellId : Request.cells)
      {
        if (Data.installed.contains(CellId)) continue;
        const auto [X,Y] = CellId;
        Box(2, Project(G,{double(X)/columns,double(Y+1)/rows}),TileSize,
            Data.tiles.contains(CellId) ? FLinearColor(.04f,.21f,.54f,.38f) : FLinearColor(.65f,.14f,.07f));
      }
      if (Model->Destination >= 0)
      {
        const auto& Start = Data.locations[Model->Selected].starts[Model->Start];
        Line({Project(G,{Start.longitude_deg,Start.latitude_deg}),Project(G,Data.locations[Model->Destination].point)},
             Request.gap ? Amber : Accent, 2.5f);
      }
      for (int32 I=0; I<static_cast<int32>(Data.locations.size()); ++I)
      {
        const auto& Entry = Data.locations[I];
        if (!Model->Visible(I) && I != Model->Selected && I != Model->Destination) continue;
        const auto P = Project(G, Entry.point);
        const auto Color = Entry.starts.empty() ? FLinearColor::White : Accent;
        if (Width > 1.4 && I != Model->Selected && I != Model->Destination)
        {
          Box(4, P-FVector2f(3,3),{6,6},Color);
          continue;
        }
        TArray<FVector2f> Ring;
        for (int32 J=0; J<=24; ++J)
        {
          const float Angle = J*UE_PI/12;
          Ring.Add(P + FVector2f(FMath::Cos(Angle), FMath::Sin(Angle))*10);
        }
        Line(MoveTemp(Ring),Color,2);
        Line({P-FVector2f(3,-5),P+FVector2f(3,-5)},Color,3);
        Box(4, P+FVector2f(15,-13), {84,26}, Background);
        Text(P+FVector2f(23,-9), String(Entry.id), Color);
      }
    }
    Text({16,14}, FString::Printf(TEXT("%.3f° N    %.3f° E"),Center.lat,Center.lon), Muted);
    const int32 Km = Width>3 ? 100 : Width>.5 ? 10 : 1;
    const float Distance = Km*Scale(G)/71.7;
    Box(4, {18,Size.Y-20}, {Distance,2}, Muted);
    Text({18,Size.Y-44}, FString::Printf(TEXT("%d km"),Km), Muted);
    return Layer+6;
  }
private:
  double Scale(const FGeometry& G) const { return FMath::Max(1., G.GetLocalSize().X/Width); }
  FVector2f Project(const FGeometry& G, Position P) const
  {
    return FVector2f(G.GetLocalSize())*.5f + FVector2f((P.lon-Center.lon)*Scale(G),(Center.lat-P.lat)*Scale(G)/.645);
  }
  struct FPreview
  {
    FIntPoint Min{MAX_int32,MAX_int32};
    FIntPoint Max{MIN_int32,MIN_int32};
    TSharedPtr<FSlateDynamicImageBrush> Image;
  };
  std::map<std::string,FPreview> Previews;
  Position Center{15.45,49.8};
  double Width = 8.6;
  FVector2D Last{};
  TSharedPtr<FLocationView> Model;
  TDelegate<void(int32)> Pick;
};

void SFlyingLocationBrowser::Construct(const FArguments& Args)
{
  Launch = Args._OnLaunch;
  Prepare = Args._OnPrepare;
  Pause = Args._OnPause;
  View = MakeShared<FLocationView>();
  ChildSlot
  [
    SNew(SBorder).BorderImage(White()).BorderBackgroundColor(Background).Padding(22)
    [
      SNew(SVerticalBox)
      +SVerticalBox::Slot().AutoHeight().Padding(0,0,0,16)
      [
        SNew(SHorizontalBox)
        +SHorizontalBox::Slot().AutoWidth().VAlign(VAlign_Center).Padding(0,0,32,0)
        [ Label(TEXT("FLYING"),22,Accent,true) ]
        +SHorizontalBox::Slot().AutoWidth()[ SAssignNew(Tabs,SVerticalBox) ]
      ]
      +SVerticalBox::Slot().FillHeight(1)
      [
        SAssignNew(Body,SHorizontalBox)
        +SHorizontalBox::Slot().FillWidth(.26f)
        [
          SNew(SBorder).BorderImage(White()).BorderBackgroundColor(Panel).Padding(16)
          [
            SNew(SVerticalBox)
            +SVerticalBox::Slot().AutoHeight().Padding(0,0,0,12)
            [
              SAssignNew(Search,SEditableTextBox).HintText(FText::FromString(TEXT("Město nebo kód letiště")))
              .Font(Font(12)).Padding(10)
              .OnTextChanged_Lambda([this](const FText& Value) {
                View->Query = Value.ToString();
                ListLocations();
                Chart->Invalidate(EInvalidateWidgetReason::Paint);
              })
            ]
            +SVerticalBox::Slot()[SNew(SScrollBox)+SScrollBox::Slot()[SAssignNew(List,SVerticalBox)]]
          ]
        ]
        +SHorizontalBox::Slot().FillWidth(.46f).Padding(12,0)
        [
          SNew(SVerticalBox)
          +SVerticalBox::Slot()[SAssignNew(Chart,SLocationChart).Model(View).OnPick(this,&SFlyingLocationBrowser::Select)]
          +SVerticalBox::Slot().AutoHeight().Padding(0,10,0,0)
          [
            SNew(SHorizontalBox)
            +SHorizontalBox::Slot().AutoWidth()[Button(TEXT("Česko"),[this] {
              Chart->Focus(true);
            })]
            +SHorizontalBox::Slot().Padding(12,0,0,0).VAlign(VAlign_Center)
            [ Label(TEXT("Zelená  ·  staženo       Modrá  ·  ke stažení"),10) ]
          ]
        ]
        +SHorizontalBox::Slot().FillWidth(.28f)
        [
          SNew(SBorder).BorderImage(White()).BorderBackgroundColor(Panel).Padding(18)
          [SNew(SScrollBox)+SScrollBox::Slot()[SAssignNew(Card,SVerticalBox)]]
        ]
      ]
      +SVerticalBox::Slot().AutoHeight().Padding(0,14,0,0)
      [
        SNew(SHorizontalBox)
        +SHorizontalBox::Slot().VAlign(VAlign_Center)[SAssignNew(Message,STextBlock).Font(Font(11)).AutoWrapText(true)]
        +SHorizontalBox::Slot().AutoWidth()[SAssignNew(PauseButton,SBox)[Button(TEXT("Pozastavit"),[this] { Pause.ExecuteIfBound(); })]]
      ]
    ]
  ];
  Status(TEXT("Kontroluji instalované lokality…"), true);
  PauseButton->SetVisibility(EVisibility::Collapsed);
}

void SFlyingLocationBrowser::Status(const FString& Text, bool bBusy)
{
  Message->SetText(FText::FromString(Text));
  Body->SetEnabled(!bBusy);
  Tabs->SetEnabled(!bBusy);
  PauseButton->SetVisibility(bBusy ? EVisibility::Visible : EVisibility::Collapsed);
}

void SFlyingLocationBrowser::Refresh(std::shared_ptr<const Catalog> Data, const FString& Text)
{
  const bool First = !View->Catalog;
  View->Catalog = MoveTemp(Data);
  Chart->LoadPreviews();
  Status(Text,false);
  if (First || !View->Catalog || View->Selected < 0 || (View->bFly && View->Catalog->locations[View->Selected].starts.empty()))
  {
    const bool Installed = View->Catalog && std::any_of(View->Catalog->locations.begin(),View->Catalog->locations.end(),
      [](const Location& Item){ return !Item.starts.empty(); });
    ChangeTab(Installed);
  }
  else Update();
}

void SFlyingLocationBrowser::ChangeTab(bool Fly)
{
  View->bFly = Fly;
  View->bChooseTarget = false;
  View->Destination = INDEX_NONE;
  View->Selected = INDEX_NONE;
  View->Start = 0;
  View->Mode = 2;
  Search->SetText(FText::GetEmpty());
  if (View->Catalog)
  {
    const auto& Items = View->Catalog->locations;
    for (int32 I=0; I<static_cast<int32>(Items.size()); ++I)
      if (View->Visible(I)) { View->Selected = I; break; }
    if (Fly && View->Selected < 0) View->bInstalledOnly = false;
  }
  Update();
}

void SFlyingLocationBrowser::Select(int32 Index)
{
  if (View->bChooseTarget)
  {
    View->Destination = Index;
    View->bChooseTarget = false;
    Search->SetText(FText::GetEmpty());
  }
  else
  {
    View->Selected = Index;
    View->Destination = INDEX_NONE;
    View->Start = 0;
    View->Mode = 2;
  }
  Update();
}

void SFlyingLocationBrowser::Update()
{
  Tabs->ClearChildren();
  Tabs->AddSlot().AutoHeight()
  [
    SNew(SHorizontalBox)
    +SHorizontalBox::Slot().AutoWidth()[Button(TEXT("Létat"),[this]{ ChangeTab(true); },View->bFly)]
    +SHorizontalBox::Slot().AutoWidth().Padding(6,0)[Button(TEXT("Lokality"),[this]{ ChangeTab(false); },!View->bFly)]
  ];
  ListLocations();
  Details();
  Chart->Focus();
}

void SFlyingLocationBrowser::ListLocations()
{
  List->ClearChildren();
  if (!View->bFly)
  {
    List->AddSlot().AutoHeight().Padding(0,0,0,16)
    [
      SNew(SHorizontalBox)
      +SHorizontalBox::Slot().AutoWidth()[Button(TEXT("Vše"),[this]{ View->bInstalledOnly=false; ChangeTab(false); },!View->bInstalledOnly)]
      +SHorizontalBox::Slot().AutoWidth().Padding(4,0)[Button(TEXT("Stažené"),[this]{ View->bInstalledOnly=true; ChangeTab(false); },View->bInstalledOnly)]
    ];
  }
  else List->AddSlot().AutoHeight().Padding(0,0,0,10)[Label(View->bChooseTarget ? TEXT("Vybrat cíl") : TEXT("Letiště odletu"))];
  int32 Count = 0;
  if (View->Catalog)
  {
    for (int32 I=0; I<static_cast<int32>(View->Catalog->locations.size()); ++I)
    {
      if (!View->Visible(I)) continue;
      const auto& Item = View->Catalog->locations[I];
      const FString State = Item.starts.empty() ? TEXT("Ke stažení") : TEXT("Staženo");
      List->AddSlot().AutoHeight().Padding(0,0,0,6)
      [ Button(String(Item.name)+TEXT("\n")+String(Item.id)+TEXT("  ·  ")+State,[this,I]{ Select(I); },I==View->Selected) ];
      ++Count;
    }
  }
  if (!Count) List->AddSlot().AutoHeight()[Label(TEXT("Žádná odpovídající lokalita."))];
}

void SFlyingLocationBrowser::Details()
{
  Card->ClearChildren();
  if (View->Selected < 0)
  {
    if (View->bFly && View->Catalog)
    {
      Card->AddSlot().AutoHeight().Padding(0,0,0,12)[Label(TEXT("Před prvním letem si stáhněte lokalitu."))];
      Card->AddSlot().AutoHeight()[Button(TEXT("Vybrat lokalitu"),[this]{ ChangeTab(false); },true)];
    }
    else Card->AddSlot().AutoHeight()[Label(TEXT("Vyberte letiště na mapě nebo v seznamu."))];
    return;
  }
  auto Add = [this](TSharedRef<SWidget> Widget) { Card->AddSlot().AutoHeight().Padding(0,0,0,11)[Widget]; };
  const auto& Airport = View->Catalog->locations[View->Selected];
  Add(Label(String(Airport.id),13,Accent,true));
  Add(Label(String(Airport.name),20,FLinearColor::White,true));
  Add(Label(TEXT("Dráha  ")+String(Airport.runways)));
  if (View->bFly)
  {
    if (Airport.starts.empty()) return;
    if (Airport.starts.size() > 1)
    {
      Add(Label(TEXT("Startovní pozice")));
      for (int32 I=0; I<static_cast<int32>(Airport.starts.size()); ++I)
        Add(Button(String(Airport.starts[I].location_id),[this,I]{ View->Start=I; View->Mode=2; Update(); },View->Start==I));
    }
    const auto& Point = Airport.starts[View->Start];
    Add(Label(FString::Printf(TEXT("Start   %.4f° N   %.4f° E"),Point.latitude_deg,Point.longitude_deg),11));
    const bool Trainer = CanUseTrainer(Airport);
    const bool Strip = Trainer;
    if (Airport.detailed && !Trainer)
    {
      Add(Label(TEXT("Chybí sdílené modely nebo letový modul. Zkontrolujte instalaci hry."),11,Amber));
      return;
    }
    if (Trainer)
      Add(Label(TEXT("Flying Trainer One   ·   JSBSim"),12,Accent,true));
    if (Strip)
    {
      Add(Label(TEXT("Cvičná dráha ") + String(Airport.runways).Left(String(Airport.runways).Find(TEXT("/"))) + TEXT("   ·   neověřená plocha"),11,Amber));
      Add(Button(TEXT("Na dráze  ·  rychlý start"),[this]{ View->Mode=LocationMode::Strip; Details(); }, View->Mode==LocationMode::Strip));
      Add(Button(TEXT("Na dráze  ·  ruční start"),[this]{ View->Mode=LocationMode::Cold; Details(); }, View->Mode==LocationMode::Cold));
    }
    else if (Point.ground_eligible)
    {
      Add(Button(TEXT("Vypnutý motor"),[this]{ View->Mode=0; Details(); }, View->Mode==0));
      Add(Button(TEXT("Připraven k pojíždění"),[this]{ View->Mode=1; Details(); }, View->Mode==1));
    }
    Add(Button(TEXT("Ve vzduchu  ·  +450 m"),[this]{ View->Mode=2; Details(); },View->Mode==2));
    if (Trainer && View->Mode == 2)
      Add(Label(TEXT("Autopilot zapnutý   ·   Z vypne řízení"),11));
    if (!Strip && !Point.ground_eligible) Add(Label(TEXT("Pro tuto pozici je povolen pouze start ve vzduchu."),11));
    if (View->Destination >= 0)
    {
      const auto& Target = View->Catalog->locations[View->Destination];
      Add(Label(TEXT("Cíl  ·  ")+String(Target.name),14,Accent,true));
      const double DeltaLat = FMath::DegreesToRadians(Target.point.lat - Point.latitude_deg);
      const double DeltaLon = FMath::DegreesToRadians(Target.point.lon - Point.longitude_deg);
      const double HalfChord = FMath::Square(FMath::Sin(DeltaLat/2)) +
        FMath::Cos(FMath::DegreesToRadians(Point.latitude_deg)) * FMath::Cos(FMath::DegreesToRadians(Target.point.lat)) *
        FMath::Square(FMath::Sin(DeltaLon/2));
      const double DistanceKm = 12742. * FMath::Asin(FMath::Sqrt(HalfChord));
      Add(Label(FString::Printf(TEXT("Vzdálenost   %.1f km   ·   %.1f NM"),DistanceKm,DistanceKm/1.852)));
      Add(Button(TEXT("Odebrat cíl"),[this]{ View->Destination=-1; Update(); }));
    }
    else if (View->Catalog->locations.size() > 1)
      Add(Button(View->bChooseTarget ? TEXT("Zrušit výběr cíle") : TEXT("Přidat cíl"), [this] {
        View->bChooseTarget = !View->bChooseTarget;
        Search->SetText(FText::GetEmpty());
        Update();
      }));
  }
  const auto Request = View->Plan();
  if (!Request.prepare.empty())
  {
    Add(Label(TEXT("Krajina 10 × 10 km  ·  letiště a dráhy\nBudovy, vegetace, silnice a osvětlení"),11));
    Add(Label(TEXT("První příprava může trvat desítky minut.\nPočítejte s alespoň 10 GB volného místa."),11,Amber));
    Add(Button(TEXT("Stáhnout a připravit"), [this,Request]{ Prepare.ExecuteIfBound(Request); },true));
    return;
  }
  if (Request.gap)
  {
    Add(Label(TEXT("Na trase chybí pokrytí v katalogu. Zvolte jiný cíl nebo místní let."),12,Amber));
    return;
  }
  if (Request.bytes)
  {
    Add(Label(FString::Printf(TEXT("Stažení včetně terénu\n%.1f MB na disku"), Request.bytes/1.e6)));
    Add(Button(View->bFly ? TEXT("Stáhnout chybějící data") : TEXT("Stáhnout a připravit"),
               [this,Request]{ Prepare.ExecuteIfBound(Request); },true));
  }
  else if (Airport.starts.empty() || (View->Destination >= 0 && View->Catalog->locations[View->Destination].starts.empty()))
  {
    Add(Label(TEXT("V balíčku chybí použitelná startovní pozice. Ověřte verzi katalogu."),12,Amber));
  }
  else if (!View->bFly)
  {
    Add(Label(TEXT("Staženo  ·  připraveno offline"),12,Accent));
    Add(Button(TEXT("Vybrat start"),[this] {
      const int32 Selected = View->Selected;
      ChangeTab(true);
      Select(Selected);
    },true));
  }
  else
  {
    if (View->Destination >= 0) Add(Label(TEXT("Celá trasa je dostupná offline."),11,Accent));
    Add(Button(TEXT("Zahájit let"),[this]{ Launch.ExecuteIfBound(View->Selected,View->Start,View->Mode,View->Destination); },true));
    Add(Label(TEXT("Klávesou M se vrátíte do menu."),10));
  }
}
