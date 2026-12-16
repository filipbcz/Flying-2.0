#pragma once

#include "CoreMinimal.h"
#include "LocationCatalog.h"
#include "Widgets/SCompoundWidget.h"

// Explicit training choices are separate from catalog-approved ground starts.
namespace LocationMode
{
  constexpr int32 Strip = 3;
  constexpr int32 Cold = 4;
}
bool CanUseTrainer(const flying::locations::Location& Airport);

struct FLocationView
{
  std::shared_ptr<const flying::locations::Catalog> Catalog;
  int32 Selected = INDEX_NONE;
  int32 Destination = INDEX_NONE;
  int32 Start = 0;
  int32 Mode = 2;
  bool bFly = false;
  bool bChooseTarget = false;
  bool bInstalledOnly = false;
  FString Query;

  bool Visible(int32 Index) const;
  flying::locations::Plan Plan() const;
};

class SFlyingLocationBrowser final : public SCompoundWidget
{
public:
  DECLARE_DELEGATE_FourParams(FLaunch, int32, int32, int32, int32);
  DECLARE_DELEGATE_OneParam(FPrepare, flying::locations::Plan);
  SLATE_BEGIN_ARGS(SFlyingLocationBrowser) {}
  SLATE_EVENT(FLaunch, OnLaunch)
  SLATE_EVENT(FPrepare, OnPrepare)
  SLATE_EVENT(FSimpleDelegate, OnPause)
  SLATE_END_ARGS()

  void Construct(const FArguments& Args);
  void Refresh(std::shared_ptr<const flying::locations::Catalog> Catalog, const FString& Message);
  void Status(const FString& Text, bool bBusy);

private:
  void Update();
  void Select(int32 Index);
  void ChangeTab(bool bFly);
  void ListLocations();
  void Details();
  FLaunch Launch;
  FPrepare Prepare;
  FSimpleDelegate Pause;
  TSharedPtr<FLocationView> View;
  TSharedPtr<class SLocationChart> Chart;
  TSharedPtr<class SVerticalBox> Tabs, List, Card;
  TSharedPtr<class SEditableTextBox> Search;
  TSharedPtr<class STextBlock> Message;
  TSharedPtr<class SWidget> Body, PauseButton;
};
