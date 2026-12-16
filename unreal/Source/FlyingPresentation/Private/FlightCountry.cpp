#include "Algo/BinarySearch.h"
#include "FlightCountry.h"
#include "Components/HierarchicalInstancedStaticMeshComponent.h"
#include "Components/LocalFogVolumeComponent.h"
#include "Engine/StaticMesh.h"
#include "GameFramework/Actor.h"
#include "Materials/MaterialInstanceDynamic.h"
#include "Misc/FileHelper.h"
#include "ProceduralMeshComponent.h"
#include "Serialization/MemoryReader.h"

namespace
{
UStaticMesh *Kit(const TCHAR *Name)
{
  return LoadObject<UStaticMesh>(
      nullptr,
      *FString::Printf(TEXT("/Game/Flying/RegionalPreview/LKCTRE/Flight/Country/SM_%s.SM_%s"), Name, Name));
}
template <typename T> T *Batch(AActor &Owner, UStaticMesh *Mesh, int Range, bool Shadows = false)
{
  auto *Part = NewObject<T>(&Owner);
  Part->SetupAttachment(Owner.GetRootComponent());
  Part->SetCanEverAffectNavigation(false);
  Part->SetCollisionEnabled(ECollisionEnabled::NoCollision);
  Part->SetCastShadow(Shadows);
  Part->SetStaticMesh(Mesh);
  if (Range > 0)
    Part->SetCullDistances(Range * 80, Range * 100);
  return Part;
}
} // namespace

bool FFlightCountry::Load(AActor &Owner, const FString &Folder, const uint8 *SurfaceHash)
{
  TArray<uint8> Bytes;
  if (!FFileHelper::LoadFileToArray(Bytes, *(Folder / TEXT("country.bin"))) || Bytes.Num() < 40 ||
      FMemory::Memcmp(Bytes.GetData(), "LKFIELD2", 8) ||
      FMemory::Memcmp(Bytes.GetData() + 8, SurfaceHash, 20))
    return false;
  FMemoryReader Data(Bytes);
  Data.Seek(28);
  int32 N, R, M;
  Data << N << R << M;
  if (N < 1 || N > 100000 || R < 1 || R > 4000 || M < 0 || M > 32 || Bytes.Num() < 40 + N * 36 + M * 12)
    return false;
  static const TCHAR *Names[] = {
      TEXT("Car0"),  TEXT("Car1"),    TEXT("Car2"),   TEXT("Car3"),    TEXT("Tractor"), TEXT("Cow"),
      TEXT("Deer"),  TEXT("Bird"),    TEXT("Hedge"),  TEXT("Fence"),   TEXT("Shelter"), TEXT("Sign"),
      TEXT("Shed"),  TEXT("Chimney"), TEXT("Stack"),  TEXT("Steeple"), TEXT("Pylon"),   TEXT("Pole"),
      TEXT("Cable"), TEXT("Stripe"),  TEXT("Garden"), TEXT("Lookout")};
  constexpr int Range[] = {650, 650, 650, 650,  800,  400,  320, 280, 480, 350, 600,
                           370, 780, 520, 3800, 4600, 2500, 950, 500, 680, 330, 4200};
  static_assert(UE_ARRAY_COUNT(Range) == UE_ARRAY_COUNT(Names));
  TArray<FTransform> Instances[UE_ARRAY_COUNT(Names)];
  for (int I = 0; I < N; ++I)
  {
    float K, Yaw, Pitch;
    FVector3f P, S;
    Data << K << P << Yaw << Pitch << S;
    if (!FMath::IsFinite(K) || K < 0 || K >= UE_ARRAY_COUNT(Names) || P.ContainsNaN() || S.ContainsNaN() ||
        !FMath::IsFinite(Yaw + Pitch))
      return false;
    const auto Location = FVector(P) * 100.;
    Instances[int(K)].Emplace(FRotator(Pitch, Yaw, 0), Location, FVector(S));
    if (K == 13 || K == 14)
      Vents.Add(Location + FVector(0, 0, K == 13 ? 166. : 2600.));
  }
  for (int I = 0; I < UE_ARRAY_COUNT(Names); ++I)
  {
    UStaticMesh *Mesh = Kit(Names[I]);
    if (!Mesh)
      return false;
    if (!Instances[I].IsEmpty())
    {
      auto *Group =
          Batch<UHierarchicalInstancedStaticMeshComponent>(Owner, Mesh, Range[I], I == 15 || I == 21);
      Group->AddInstances(Instances[I], false, false);
      Group->RegisterComponent();
    }
    if (I < UE_ARRAY_COUNT(Moving))
    {
      Moving[I] = Batch<UInstancedStaticMeshComponent>(Owner, Mesh, Range[I], I <= 4);
      Moving[I]->RegisterComponent();
    }
  }
  for (int I = 0; I < M; ++I)
  {
    FVector3f P;
    Data << P;
    if (P.ContainsNaN())
      return false;
    auto *Patch = NewObject<ULocalFogVolumeComponent>(&Owner);
    Patch->SetupAttachment(Owner.GetRootComponent());
    Patch->SetRelativeLocation(FVector(P) * 100.);
    Patch->SetRelativeScale3D(FVector(68.));
    Patch->SetRadialFogExtinction(.02f);
    Patch->SetHeightFogFalloff(86.f);
    Patch->SetHeightFogOffset(.04f);
    Patch->SetVisibility(false);
    Patch->RegisterComponent();
    Fog.Add(Patch);
  }
  for (int I = 0; I < R; ++I)
  {
    if (Data.TotalSize() - Data.Tell() < 12)
      return false;
    auto &Path = Routes.AddDefaulted_GetRef();
    int32 Points;
    Data << Path.Kind << Points << Path.Speed;
    if (Path.Kind < 0 || Path.Kind >= UE_ARRAY_COUNT(Moving) || Points < 2 || Points > 10000 ||
        Data.TotalSize() - Data.Tell() < 12 * Points || !(Path.Speed > 0 && Path.Speed < 40))
      return false;
    double Length = 0;
    for (int J = 0; J < Points; ++J)
    {
      FVector3f V;
      Data << V;
      if (V.ContainsNaN())
        return false;
      FVector P = FVector(V) * 100.;
      if (J)
        Length += FVector::Dist(P, Path.P.Last());
      Path.P.Add(P);
      Path.Distance.Add(Length);
    }
    if (Length < 1)
      return false;
  }
  Trees[0] = Kit(TEXT("WoodSpruce"));
  Trees[1] = Kit(TEXT("WoodPine"));
  Trees[2] = Kit(TEXT("WoodBirch"));
  if (!Trees[0].IsValid() || !Trees[1].IsValid() || !Trees[2].IsValid())
    return false;
  for (int I = 0; I < 2; ++I)
  {
    Foliage[I] = UMaterialInstanceDynamic::Create(Trees[0]->GetMaterial(0), &Owner);
    if (!Foliage[I].IsValid())
      return false;
    Foliage[I]->SetScalarParameterValue(TEXT("Species"), I + 1.f);
  }
  auto *Mist = LoadObject<UMaterialInterface>(
      nullptr, TEXT("/Game/Flying/RegionalPreview/LKCTRE/Flight/M_PropellerArc.M_PropellerArc"));
  if (!Mist)
    return false;
  Plumes = NewObject<UProceduralMeshComponent>(&Owner);
  Plumes->SetupAttachment(Owner.GetRootComponent());
  Plumes->SetCollisionEnabled(ECollisionEnabled::NoCollision);
  Plumes->SetCanEverAffectNavigation(false);
  Plumes->SetCastShadow(false);
  Plumes->SetMaterial(0, Mist);
  Plumes->RegisterComponent();
  UE_LOG(LogTemp, Display, TEXT("LKCTRE country ready: %d props, %d paths, %d valleys"), N, R, M);
  return Data.AtEnd() && !Data.IsError();
}

void FFlightCountry::Forest(AActor &Owner, UStaticMesh *Original, const TArray<FTransform> &Roots)
{
  // Cluster species at stand scale. Preserve every measured crown location and height.
  TArray<FTransform> Stand[4];
  for (const auto &T : Roots)
  {
    const FVector P = T.GetLocation() * .01;
    const float Group = FMath::PerlinNoise2D(FVector2D(P.X, P.Y) / 170.);
    FRandomStream Pick(GetTypeHash(P));
    const bool Tall = T.GetScale3D().Z > .88;
    const bool Needle = Pick.FRand() < (Tall ? .57 : .18) + Group * .65;
    const int K = Needle ? (Pick.FRand() < .64 + Group * .44 ? 0 : 1) : (Pick.FRand() < .38 ? 2 : 3);
    FTransform Copy = T;
    if (K < 3)
    {
      const double Breadth = Pick.FRandRange(.82f, 1.32f);
      Copy.SetScale3D(T.GetScale3D() * FVector(Breadth, Breadth, 1.));
    }
    Stand[K].Add(Copy);
  }
  UE_LOG(LogTemp, Display, TEXT("LKCTRE forest spruce %d pine %d birch %d broadleaf %d"), Stand[0].Num(),
         Stand[1].Num(), Stand[2].Num(), Stand[3].Num());
  for (int K = 0; K < 4; ++K)
  {
    if (Stand[K].IsEmpty())
      continue;
    auto *Group =
        Batch<UHierarchicalInstancedStaticMeshComponent>(Owner, K < 3 ? Trees[K].Get() : Original, 0, K == 3);
    if (K < 3)
      Group->SetMaterial(0, Foliage[K == 2 ? 0 : 1].Get());
    Group->AddInstances(Stand[K], false, false);
    Group->RegisterComponent();
  }
}

void FFlightCountry::Update(const FVector &Eye, double Seconds, const FlightWeather &W,
                            const FlightClimate &C, float Day)
{
  const bool Winter = C.season == 3;
  if (LastSeason != C.season)
  {
    LastSeason = C.season;
    for (auto &Mat : Foliage)
      Mat->SetScalarParameterValue(TEXT("Season"), C.season);
  }
  const float Mist = 1. - FMath::SmoothStep(600., 4200., W.visibility);
  if (FMath::Abs(FogLevel - Mist) > .02f || (Mist == 0 && FogLevel != 0))
  {
    FogLevel = Mist;
    for (auto &Patch : Fog)
    {
      Patch->SetHeightFogExtinction(.99f * Mist);
      Patch->SetVisibility(Mist > .01f);
    }
  }
  if (Seconds - LastUpdate < (C.detail ? .025 : .055) && Seconds >= LastUpdate)
    return;
  LastUpdate = Seconds;
  TArray<FTransform> Active[8];
  for (int I = 0; I < Routes.Num(); ++I)
  {
    const auto &Path = Routes[I];
    if (Path.Kind == 4 && (Day < .45f || Winter || W.rain > 5))
      continue;
    if (Path.Kind == 7 && (Day < .3f || W.rain > 2))
      continue;
    const double L = Path.Distance.Last();
    const double D = FMath::Fmod(Seconds * 100. * Path.Speed + L * FMath::Frac((I + 1) * .61803398875), L);
    const int J = FMath::Clamp(Algo::UpperBound(Path.Distance, D), 1, Path.P.Num() - 1);
    const FVector P =
        FMath::Lerp(Path.P[J - 1], Path.P[J],
                    (D - Path.Distance[J - 1]) / FMath::Max(.01, Path.Distance[J] - Path.Distance[J - 1]));
    if (FVector::DistSquared(P, Eye) > FMath::Square(C.detail ? 95000. : 67000.))
      continue;
    const FVector Tangent = Path.P[J] - Path.P[J - 1];
    // Paths terminate at source coverage and junction boundaries.
    const double Scale = Path.Kind == 7 ? 1. : FMath::SmoothStep(0., 900., FMath::Min(D, L - D));
    if (Scale < .03)
      continue;
    auto Pose = Tangent.Rotation();
    if (Path.Kind == 7)
      Pose.Roll = 17 * FMath::Sin(Seconds * 1.1 + I);
    Active[Path.Kind].Emplace(Pose, P, FVector(Scale));
  }
  for (int K = 0; K < 8; ++K)
  {
    auto &Part = *Moving[K].Get();
    if (Part.GetInstanceCount() != Active[K].Num())
    {
      Part.ClearInstances();
      if (Active[K].Num())
        Part.AddInstances(Active[K], false, false);
    }
    else if (Active[K].Num())
      Part.BatchUpdateInstancesTransforms(0, Active[K], false, true, true);
  }
  // One translucent mesh for the visible, wind-advected chimney puffs.
  const float Heat = Winter ? .85f : C.season == 1 ? .035f : .31f;
  const FVector Wind(W.wind[1], -W.wind[0], 0);
  TArray<FVector> V;
  TArray<FColor> Colors;
  TArray<int32> Indices;
  int32 Max = C.detail ? 48 : 18;
  for (int I = 0; I < Vents.Num() && Max > 0; ++I)
  {
    const FVector A = Vents[I];
    if (FMath::Frac((I + 1) * .74587) > Heat || FVector::DistSquared(A, Eye) > FMath::Square(46000.))
      continue;
    --Max;
    const FVector Side = FVector::CrossProduct(A - Eye, FVector::UpVector).GetSafeNormal();
    for (int K = 0; K < 7; ++K)
    {
      const double T = FMath::Fmod(Seconds + I * .71 + K * .84, 5.88);
      const FVector Centre = A + Wind * (T * 64.) + FVector(21 * FMath::Sin(K + Seconds), 0, 195 * T);
      const int B = V.Num();
      const uint8 Gray = 32 + Day * 124;
      V.Add(Centre);
      Colors.Add(FColor(Gray, Gray, Gray, uint8((1. - T / 5.88) * 56)));
      for (int J = 0; J < 8; ++J)
      {
        const double Angle = J * PI / 4;
        V.Add(Centre + (Side * FMath::Cos(Angle) + FVector::UpVector * FMath::Sin(Angle)) * (70 + T * 93));
        Colors.Add(FColor(Gray, Gray, Gray, 0));
        Indices.Append({B, B + J + 1, B + (J + 1) % 8 + 1});
      }
    }
  }
  Plumes->SetVisibility(!V.IsEmpty());
  if (!V.IsEmpty())
  {
    auto *Prev = Plumes->GetProcMeshSection(0);
    if (Prev && Prev->ProcVertexBuffer.Num() == V.Num())
      Plumes->UpdateMeshSection(0, V, {}, TArray<FVector2D>(), Colors, {});
    else
      Plumes->CreateMeshSection(0, V, Indices, {}, TArray<FVector2D>(), Colors, {}, false);
  }
}
