#pragma once

#include "CoreMinimal.h"
#include "Misc/FileHelper.h"
#include "Misc/Paths.h"

namespace FlyingData
{
// A checkout-local pointer keeps personal data outside disposable UE build folders.
// Automation can isolate installations without copying the shared aircraft kit.
inline const FString& LibraryRoot()
{
  static const FString Root = []() -> FString
  {
#if WITH_EDITOR
    FString Configured;
    if (FFileHelper::LoadFileToString(Configured, *(FPaths::ProjectDir() / TEXT("../.forgemind-tmp/flight-data-root.txt"))))
    {
      Configured.TrimStartAndEndInline();
      if (!Configured.IsEmpty() && !FPaths::IsRelative(Configured))
      {
        FPaths::NormalizeDirectoryName(Configured);
        return Configured;
      }
    }
#endif
    return FPaths::ConvertRelativePathToFull(FPaths::ProjectSavedDir() / TEXT("Flying"));
  }();
  return Root;
}

inline FString UserRoot()
{
  FString Root = FPlatformMisc::GetEnvironmentVariable(TEXT("FLYING_DATA_ROOT"));
  return Root.IsEmpty() ? LibraryRoot() : FPaths::ConvertRelativePathToFull(Root);
}
}
