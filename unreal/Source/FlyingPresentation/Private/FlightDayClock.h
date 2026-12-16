#pragma once
#include "CoreMinimal.h"

// A tick is one 240 Hz flight step. Keep the sky clock separate from all
// forces, controller sampling, weather transitions and animation timing.
struct FFlightDayClock
{
  static constexpr int32 Hour = 3600 * 240;
  static constexpr int32 Day = Hour * 24;
  static constexpr int32 Rates[] = {1, 60, 600, 3600, 0};
  int32 Ticks = 12 * Hour;
  uint8 Mode = 0;

  void NextRate()
  {
    Mode = (Mode + 1) % UE_ARRAY_COUNT(Rates);
  }
  int32 Rate() const
  {
    return Rates[Mode];
  }
  double Hours() const
  {
    return double(Ticks) / Hour;
  }
  void Step()
  {
    Ticks = (Ticks + Rate()) % Day;
  }
  void Shift(int HoursToAdd)
  {
    Ticks = (Ticks + Day + HoursToAdd * Hour) % Day;
  }
  void SwapDayNight()
  {
    Ticks = Ticks >= 6 * Hour && Ticks < 18 * Hour ? 0 : 12 * Hour;
  }
  bool Valid() const
  {
    return Ticks >= 0 && Ticks < Day && Mode < UE_ARRAY_COUNT(Rates);
  }
  FString Readout() const
  {
    return FString::Printf(TEXT("%02d:%02d"), Ticks / Hour, Ticks / (Hour / 60) % 60);
  }
  FString SpeedLabel() const
  {
    return Rate() ? FString::Printf(TEXT("%dx"), Rate()) : FString(TEXT("HOLD"));
  }
};
