#pragma once

#include "CoreMinimal.h"
#include "GameFramework/Actor.h"
#include "FlyingLocationMenu.generated.h"

class SFlyingLocationBrowser;
class AFlyingCoreSimAircraftActor;
struct FLocationSession;

UCLASS()
class AFlyingLocationMenu final : public AActor
{
  GENERATED_BODY()
public:
  AFlyingLocationMenu();
  void Tick(float DeltaSeconds) override;
  void EndPlay(const EEndPlayReason::Type EndPlayReason) override;

private:
  void Open();
  void Close();
  void StartFlight(int32 Airport, int32 Start, int32 Mode, int32 Destination);
  void ReturnToMenu();
  void Stream();
  TSharedPtr<FLocationSession> Session;
  TSharedPtr<SFlyingLocationBrowser> Browser;
  UPROPERTY(Transient)
  TObjectPtr<AFlyingCoreSimAircraftActor> Aircraft;
  UPROPERTY(Transient)
  TObjectPtr<class UMaterialInterface> TerrainMaterial;
};
