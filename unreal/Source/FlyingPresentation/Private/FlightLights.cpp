#include "FlightLights.h"
#include "Components/PointLightComponent.h"
#include "Components/SpotLightComponent.h"
#include "GameFramework/Actor.h"
#include "Materials/MaterialInstanceDynamic.h"
#include "ProceduralMeshComponent.h"
#include "Serialization/Archive.h"

namespace
{
template <typename T> T *Attach(AActor &Owner, USceneComponent *Parent = nullptr)
{
  T *Component = NewObject<T>(&Owner);
  Component->SetMobility(EComponentMobility::Movable);
  Component->SetupAttachment(Parent ? Parent : Owner.GetRootComponent());
  return Component;
}

// A single mesh per switched group. The light material turns the four
// vertices into a camera-facing disc with a bright core and a soft halo.
struct FFixtures
{
  TArray<FVector> V;
  TArray<int32> Indices;
  TArray<FVector2D> UV;
  TArray<FColor> Colors;
  void Quad(FVector A, FVector B, FVector C, FVector D, FColor Tint)
  {
    const int32 I = V.Num();
    V.Append({A, B, C, D});
    UV.Append({{0, 0}, {1, 0}, {1, 1}, {0, 1}});
    Colors.Append({Tint, Tint, Tint, Tint});
    Indices.Append({I, I + 1, I + 2, I, I + 2, I + 3});
  }
  void Glow(FVector P, FColor Tint)
  {
    const FVector X(.02, 0, 0), Y(0, .02, 0);
    Quad(P - X - Y, P + X - Y, P + X + Y, P - X + Y, Tint);
  }
  void Rod(FVector A, FVector B, double Radius)
  {
    const auto D = (B - A).GetSafeNormal();
    FVector U, W;
    D.FindBestAxisVectors(U, W);
    const FColor Metal(62, 68, 73);
    for (int K = 0; K < 4; ++K)
    {
      const auto Side = U * Radius, Edge = W * Radius;
      Quad(A + Side - Edge, A + Side + Edge, B + Side + Edge, B + Side - Edge, Metal);
      const auto Old = U;
      U = W;
      W = -Old;
    }
  }
  UProceduralMeshComponent *Create(AActor &Owner, UMaterialInterface *Material, bool On = false,
                                   USceneComponent *Parent = nullptr)
  {
    auto *Mesh = Attach<UProceduralMeshComponent>(Owner, Parent);
    Mesh->SetCollisionEnabled(ECollisionEnabled::NoCollision);
    Mesh->SetCanEverAffectNavigation(false);
    Mesh->SetCastShadow(false);
    Mesh->SetVisibility(On);
    Mesh->CreateMeshSection(0, V, Indices, {}, UV, Colors, {}, false);
    Mesh->SetMaterial(0, Material);
    Mesh->RegisterComponent();
    return Mesh;
  }
};

UMaterialInstanceDynamic *Beacon(AActor &Owner, float Power, bool bStreet = false)
{
  auto *Template = LoadObject<UMaterialInterface>(
      nullptr, bStreet ? TEXT("/Game/Flying/FlightLibrary/Flight/M_StreetLamp.M_StreetLamp")
                       : TEXT("/Game/Flying/FlightLibrary/Flight/M_FlightBeacon.M_FlightBeacon"));
  if (!Template)
    return nullptr;
  auto *Instance = UMaterialInstanceDynamic::Create(Template, &Owner);
  Instance->SetScalarParameterValue(TEXT("Power"), Power);
  return Instance;
}

USpotLightComponent *Spot(AActor &Owner, float Inner, float Outer, float Radius, float Candela,
                          FLinearColor Tint)
{
  auto *Light = Attach<USpotLightComponent>(Owner);
  Light->SetVisibility(false);
  Light->SetCastShadows(false);
  Light->SetIntensityUnits(ELightUnits::Candelas);
  Light->SetInnerConeAngle(Inner);
  Light->SetOuterConeAngle(Outer);
  Light->SetAttenuationRadius(Radius);
  Light->SetIntensity(Candela);
  Light->SetLightColor(Tint);
  Light->RegisterComponent();
  return Light;
}
} // namespace

bool FAircraftLights::Create(AActor &Aircraft, UProceduralMeshComponent &Rudder)
{
  auto *Material = Beacon(Aircraft, 3.8f);
  if (!Material)
    return false;
  FFixtures Nav, Tail, Landing;
  // Local centimetres on the trainer: forward X, starboard Y, up Z.
  const FVector Lenses[] = {
      {-12, -548, 103}, {-12, 548, 103}, FVector(-579, 0, 115) - Rudder.GetRelativeLocation()};
  const FColor Tints[] = {{255, 4, 1, 48}, {1, 255, 36, 48}, {255, 244, 221, 29}};
  for (int I = 0; I < 3; ++I)
  {
    // The white tail lens follows the animated rudder.
    (I == 2 ? Tail : Nav).Glow(Lenses[I], Tints[I]);
    auto *Light = Attach<UPointLightComponent>(Aircraft, I == 2 ? &Rudder : nullptr);
    Light->SetRelativeLocation(Lenses[I] + FVector(0, 0, 5));
    Light->SetVisibility(false);
    Light->SetCastShadows(false);
    Light->SetLightColor(FLinearColor::FromSRGBColor(Tints[I]));
    Light->SetAttenuationRadius(96.f);
    Light->SetIntensityUnits(ELightUnits::Candelas);
    Light->SetIntensity(I == 2 ? .055f : .36f);
    Light->RegisterComponent();
    Reflections.Add(Light);
  }
  Positions = Nav.Create(Aircraft, Material);
  White = Tail.Create(Aircraft, Material, false, &Rudder);
  const FVector Lamp(54, -282, 94);
  Landing.Glow(Lamp, FColor(255, 244, 213, 94));
  Lens = Landing.Create(Aircraft, Material);
  Beam = Spot(Aircraft, 3.f, 11.f, 19500.f, 6900.f, FLinearColor(1.f, .91f, .74f));
  Beam->SetRelativeLocationAndRotation(Lamp, FRotator(-3.8, 2.4, 0));
  return true;
}

void FAircraftLights::Update(bool Nav, bool Landing)
{
  if (!Positions.IsValid() || !White.IsValid() || !Lens.IsValid() || !Beam.IsValid())
    return;
  Positions->SetVisibility(Nav);
  White->SetVisibility(Nav);
  for (auto &Light : Reflections)
    Light->SetVisibility(Nav);
  Lens->SetVisibility(Landing);
  Beam->SetVisibility(Landing);
}

bool FGroundLights::Load(AActor &Region, FArchive &Data, const uint8 *SurfaceHash)
{
  uint8 Header[28];
  if (Data.TotalSize() < 36)
    return false;
  Data.Serialize(Header, 28);
  if (Data.IsError() || FMemory::Memcmp(Header, "LKNIGHT4", 8) ||
      FMemory::Memcmp(Header + 8, SurfaceHash, 20))
    return false;
  int32 Count, Rows;
  Data << Count << Rows;
  if (Count < 1 || Count > 50000 || Rows < 2 || Rows > 1000 || Data.TotalSize() < 36 + 24 * Count + 36 * Rows)
    return false;
  auto *Post = LoadObject<UMaterialInterface>(
      nullptr, TEXT("/Game/Flying/FlightLibrary/Flight/M_TrainerCockpit.M_TrainerCockpit"));
  StreetPower = Beacon(Region, 0, true);
  StripPower = Beacon(Region, 0);
  if (!Post || !StreetPower.IsValid() || !StripPower.IsValid())
    return false;
  FFixtures StreetLights, Poles, SideLights, Approach[2], Stop[2];
  FRandomStream Random(2317);
  for (int I = 0; I < Count; ++I)
  {
    FVector3f Base, Head;
    Data << Base << Head;
    if (Base.ContainsNaN() || Head.ContainsNaN())
      return false;
    const FVector A = FVector(Base) * 100., B = FVector(Head) * 100.;
    const FVector Elbow(A.X, A.Y, B.Z);
    Heads.Add(B);
    Poles.Rod(A - FVector(0, 0, 40), Elbow, 5.5);
    Poles.Rod(Elbow, B, 3.);
    Poles.Rod(B - FVector(0, 0, 5), B + FVector(0, 0, 6), 18);
    StreetLights.Glow(B - FVector(0, 0, 9),
                      Random.FRand() < .75f ? FColor(255, 142, 51, 212) : FColor(255, 200, 127, 188));
  }
  Poles.Create(Region, Post, true);
  Street = StreetLights.Create(Region, StreetPower.Get());
  for (int I = 0; I < 32; ++I)
    Pools.Add(Spot(Region, 12, 68, 2000, 0, FLinearColor(1.f, .54f, .22f)));

  // The actual strip surface is a sequence of left/centre/right rows.
  // White edge lights, green approaching each end and red looking out.
  for (int I = 0; I < Rows; ++I)
  {
    FVector3f L, C, R;
    Data << L << C << R;
    if (L.ContainsNaN() || C.ContainsNaN() || R.ContainsNaN())
      return false;
    const FVector Left = FVector(L) * 100., Right = FVector(R) * 100.;
    const FVector Up(0, 0, 43);
    if (I > 0 && I < Rows - 1)
    {
      if (Rows > 60 && I % 7 != 0) continue;
      const auto Out = (Right - Left).GetSafeNormal() * 52.;
      SideLights.Glow(Left - Out + Up, FColor(255, 240, 201, 59));
      SideLights.Glow(Right + Out + Up, FColor(255, 240, 201, 59));
      continue;
    }
    const int End = I == 0 ? 0 : 1;
    Threshold[End] = FVector(C) * 100.;
    for (int K = 0; K <= 6; ++K)
    {
      const FVector P = FMath::Lerp(Left, Right, K / 6.) + Up;
      Approach[End].Glow(P, FColor(5, 255, 53, 68));
      Stop[End].Glow(P, FColor(255, 5, 1, 68));
    }
  }
  Edges = SideLights.Create(Region, StripPower.Get());
  for (int I = 0; I < 2; ++I)
  {
    Ends[I] = Approach[I].Create(Region, StripPower.Get());
    Reds[I] = Stop[I].Create(Region, StripPower.Get());
  }
  UE_LOG(LogTemp, Display, TEXT("Flight lights ready, %d street lamps, %d edge and 14 threshold lights"),
         Count, (Rows > 60 ? (Rows - 2)/7 : Rows - 2) * 2);
  return !Data.IsError();
}

void FGroundLights::Update(const FVector &Eye, float Strength)
{
  const bool On = Strength > .001f;
  if (Strength != PreviousStrength)
  {
    Street->SetVisibility(On);
    Edges->SetVisibility(On);
    StreetPower->SetScalarParameterValue(TEXT("Power"), Strength * .48f);
    StripPower->SetScalarParameterValue(TEXT("Power"), Strength * 1.65f);
    for (auto &Surface : StreetSurfaces)
      Surface->SetScalarParameterValue(TEXT("StreetLevel"), Strength);
    PreviousStrength = Strength;
  }
  const FVector Axis = Threshold[1] - Threshold[0];
  for (int I = 0; I < 2; ++I)
  {
    const bool Inbound = FVector::DotProduct(Eye - Threshold[I], Axis) * (I ? 1. : -1.) > 0;
    Ends[I]->SetVisibility(On && Inbound);
    Reds[I]->SetVisibility(On && !Inbound);
  }
  if (!On)
  {
    if (PreviousEye.X != 1.e9)
    {
      for (auto &L : Pools)
        L->SetVisibility(false);
      PreviousEye = FVector(1.e9);
    }
    return;
  }
  // Keep the entire settlement visible; only the nearest fixtures need
  // actual cone lights for reflections and illumination of surrounding geometry.
  if (FVector::DistSquared(Eye, PreviousEye) > FMath::Square(500.))
  {
    PreviousEye = Eye;
    TArray<int32> Nearby;
    for (int I = 0; I < Heads.Num(); ++I)
      if (FVector::DistSquared(Heads[I], Eye) < FMath::Square(55000.))
        Nearby.Add(I);
    Nearby.Sort([&](int32 A, int32 B) {
      return FVector::DistSquared(Heads[A], Eye) < FVector::DistSquared(Heads[B], Eye);
    });
    // Fade down to zero at the nearest omitted light to avoid popping
    // when the moving camera changes the order of the nearest fixtures.
    PoolRadius = Nearby.Num() > Pools.Num() ? FVector::Dist(Eye, Heads[Nearby[Pools.Num()]]) : 55000.;
    for (int I = 0; I < Pools.Num(); ++I)
    {
      Pools[I]->SetVisibility(I < Nearby.Num());
      if (I < Nearby.Num())
        Pools[I]->SetRelativeLocationAndRotation(Heads[Nearby[I]], FRotator(-90, 0, 0));
    }
  }
  for (auto &L : Pools)
    if (L->IsVisible())
    {
      const double D = FVector::Dist(Eye, L->GetRelativeLocation());
      L->SetIntensity(Strength * 110.f * (1. - FMath::SmoothStep(.6 * PoolRadius, PoolRadius, D)));
    }
}
