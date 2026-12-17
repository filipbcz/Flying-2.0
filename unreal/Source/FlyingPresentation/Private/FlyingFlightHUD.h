#pragma once
#include "../../../../core_sim/regional_flight/trainer.h"
#include "CoreMinimal.h"
#include "GameFramework/HUD.h"

#include "FlyingFlightHUD.generated.h"

namespace flying::locations { struct Catalog; }
class ACesiumGeoreference;

UCLASS()
class AFlyingFlightHUD : public AHUD
{
  GENERATED_BODY()
public:
  FString Numbers[7];
  FString Status, Sky, Wind, LocalTime, TimeRate;
  FString Departure, Destination, SceneFolder;
  FString Runway = TEXT("15/33");
  double RunwayHeading = 146.979216, RunwayLength = 350.;
  void LoadCatalogMap(const flying::locations::Catalog& Data, const ACesiumGeoreference& Geo);
  UPROPERTY(Transient)
  TArray<TObjectPtr<UTexture2D>> CatalogMaps;
  TArray<FBox2D> MapBounds;
  FString FlightLabel() const
  {
    if (!Destination.IsEmpty()) return Departure + TEXT("  >  ") + Destination;
    return (Departure.IsEmpty() ? FString(TEXT("LKCTRE")) : Departure) + TEXT("   /   RWY ") + Runway.Left(Runway.Find(TEXT("/")));
  }
  const TCHAR* FixName(int Index) const;
  FlightClimate Climate{};
  int WeatherRow = -1;
  bool bMovingMap = false;
  TrainerState Systems{};
  TrainerCommand Setup{};
  int32 SystemPage = -1, SystemRow = 0;
  FVector2D Pointer{};
  FString RadioMessage, Notice;
  uint32 Switches = 0;
  UPROPERTY(Transient)
  TObjectPtr<class UTexture2D> Chart;
  bool bShow = true;
  bool bExterior = false;
  FlightState Flight{};
  FlightInput Controls{};
  FlightWeather Weather{};
  double AltitudeMsl = 0, Mixture = 0;
  bool PanelActive = false, PanelHeld = false;
  FVector2D PanelCursor{}, PanelTarget{}, PanelRadius{};
  FVector2D SwitchLamps[14]{};
  uint8 SwitchStatus[14]{};
  FString PanelHint, PanelAction;
  TWeakObjectPtr<class UTexture> PanelTexture;
  FBox2D Screens[2];
  virtual void DrawHUD() override;

private:
  void DrawDeck();
  double DrawChart(float CenterX, float CenterY, float Size);
  void DrawAnnunciator();
  void DrawConditions();
  void DrawExterior();
};
