#include "FlightLandscape.h"
#include "Components/HierarchicalInstancedStaticMeshComponent.h"
#include "Engine/StaticMesh.h"
#include "Engine/Texture2D.h"
#include "FlyingRegionalWorld.h"
#include "Materials/MaterialInstanceDynamic.h"
#include "Misc/FileHelper.h"
#include "Misc/SecureHash.h"
#include "ProceduralMeshComponent.h"
#include "Serialization/MemoryReader.h"
#include "TextureResource.h"

namespace
{
template <typename T> T *Visual(AFlyingRegionalWorld &Region)
{
  T *Component = NewObject<T>(&Region);
  Component->SetupAttachment(Region.GetRootComponent());
  Component->SetCollisionEnabled(ECollisionEnabled::NoCollision);
  Component->SetCanEverAffectNavigation(false);
  return Component;
}

// Read the four compressed cover layers and the lamp falloff and road profile at
// its own resolution. All five mip chains use the same terrain UVs.
bool ReadCover(FArchive &Landscape, FArchive &Night, UMaterialInstanceDynamic &Material)
{
  static const FName Names[] = {TEXT("T_LKCTRE_LandCover"), TEXT("T_LKCTRE_TurfMask"),
                                TEXT("T_LKCTRE_CanopyCover"), TEXT("T_LKCTRE_CanopyNormal"),
                                TEXT("StreetFootprints")};
  const EPixelFormat Formats[] = {PF_DXT1, PF_DXT1, PF_DXT5, PF_BC5, PF_R8G8};
  for (int32 Layer = 0; Layer < UE_ARRAY_COUNT(Formats); ++Layer)
  {
    const bool Footprints = Formats[Layer] == PF_R8G8;
    const int32 Width = Footprints ? 1024 : 4096;
    FArchive &Data = Footprints ? Night : Landscape;
    auto *Texture = UTexture2D::CreateTransient(Width, Width, Formats[Layer]);
    if (!Texture)
      return false;
    Texture->SRGB = Layer == 0 || Layer == 2;
    Texture->NeverStream = true;
    Texture->AddressX = Texture->AddressY = TA_Clamp;
    auto &Mips = Texture->GetPlatformData()->Mips;
    for (int32 Size = Width; Size >= 4; Size /= 2)
    {
      int32 Count = Size * Size * (Footprints ? 2 : 1) / (Layer < 2 ? 2 : 1);
      if (Data.TotalSize() - Data.Tell() < Count)
        return false;
      if (Size != Width)
        Mips.Add(new FTexture2DMipMap(Size, Size, 1));
      auto &Bulk = Mips.Last().BulkData;
      Bulk.Lock(LOCK_READ_WRITE);
      Data.Serialize(Bulk.Realloc(Count), Count);
      Bulk.Unlock();
      if (Data.IsError())
        return false;
    }
    Texture->UpdateResource();
    Material.SetTextureParameterValue(Names[Layer], Texture);
  }
  return true;
}

struct FSection
{
  TArray<FVector3f> Points;
  TArray<FVector2f> UV;
  TArray<int32> Faces;

  bool Read(FArchive &Stream, int32 N, int32 T)
  {
    if (N < 3 || N > 1000000 || T < 1 || T > 2000000 || Stream.TotalSize() - Stream.Tell() < 20 * N + 12 * T)
      return false;
    Points.SetNumUninitialized(N);
    Faces.SetNumUninitialized(T * 3);
    UV.SetNumUninitialized(N);
    Stream.Serialize(Points.GetData(), 12 * N);
    Stream.Serialize(Faces.GetData(), 12 * T);
    Stream.Serialize(UV.GetData(), 8 * N);
    return !Stream.IsError();
  }

  bool Draw(AFlyingRegionalWorld &Region, UMaterialInterface *Material, int32 Start = 0, int32 N = -1,
            int32 First = 0, int32 T = -1, bool bBuilding = false) const
  {
    if (N < 0)
      N = Points.Num();
    if (T < 0)
      T = Faces.Num() / 3;
    if (N <= 0 || N > Points.Num() - Start || T <= 0 || T > Faces.Num() / 3 - First)
      return false;
    TArray<FVector> P, Normals;
    TArray<FVector2D> Tex;
    P.Reserve(N);
    Tex.Reserve(N);
    Normals.Init(FVector::ZeroVector, N);
    for (int32 I = Start; I < Start + N; ++I)
    {
      if (Points[I].ContainsNaN() || UV[I].ContainsNaN())
        return false;
      P.Add(FVector(Points[I]) * 100.);
      Tex.Add(FVector2D(UV[I]));
    }
    TArray<int32> Indices;
    Indices.Reserve(3 * T);
    for (int32 I = 3 * First; I < 3 * (First + T); I += 3)
    {
      for (int32 J = 0; J < 3; ++J)
      {
        const int32 Index = Faces[I + J];
        if (Index < Start || Index >= Start + N)
          return false;
        Indices.Add(Index - Start);
      }
      const int32 A = Indices.Last(2), B = Indices.Last(1), C = Indices.Last();
      const FVector Normal = FVector::CrossProduct(P[C] - P[A], P[B] - P[A]);
      Normals[A] += Normal;
      Normals[B] += Normal;
      Normals[C] += Normal;
    }
    TArray<FProcMeshTangent> Tangents;
    Tangents.Reserve(N);
    for (FVector &Normal : Normals)
    {
      Normal.Normalize();
      Tangents.Emplace(FVector::VectorPlaneProject(FVector::ForwardVector, Normal).GetSafeNormal(), false);
    }
    auto *Mesh = Visual<UProceduralMeshComponent>(Region);
    TArray<FColor> Windows;
    if (N == Points.Num() && Start == 0 && bBuilding)
    {
      // The glass swatches in lkctre_building_appearance.py occupy atlas cells
      // 40..42. Use the same tint across each connected pane, including its
      // second triangle. Seeds depend on local coordinates, never frame time.
      Windows.Init(FColor::Black, N);
      TBitArray<> Visited(false, N);
      for (int32 I = 0; I < Indices.Num(); I += 3)
      {
        const int A = Indices[I], B = Indices[I + 1], C = Indices[I + 2];
        const int Cell = FMath::FloorToInt(Tex[A].X * 8) + 8 * FMath::FloorToInt(Tex[A].Y * 8);
        if (Cell < 40 || Cell > 42)
          continue;
        FColor Tint = FColor::Black;
        if (Visited[A] || Visited[B] || Visited[C])
          Tint = Windows[Visited[A] ? A : Visited[B] ? B : C];
        else
        {
          FRandomStream R(GetTypeHash(Points[A]));
          const uint8 Threshold = uint8(R.RandRange(1, 254));
          Tint = FColor(R.RandRange(160, 255), R.RandRange(78, 146), R.RandRange(26, 63), Threshold);
        }
        Windows[A] = Windows[B] = Windows[C] = Tint;
        Visited[A] = true;
        Visited[B] = true;
        Visited[C] = true;
      }
    }
    Mesh->CreateMeshSection(0, P, Indices, Normals, Tex, Windows, Tangents, false);
    Mesh->SetMaterial(0, Material);
    Mesh->RegisterComponent();
    return true;
  }
};
} // namespace

void FFlightLandscape::Conditions(const FVector &Eye, double Seconds, const FlightWeather &W,
                                  const FlightClimate &C, float Day)
{
  Country.Update(Eye * 100., Seconds, W, C, Day);
  if (LastSeason != C.season || FMath::Abs(LastWet - W.wetness) > .005)
  {
    if (LastSeason != C.season)
    {
      LastEye = FVector(1.e9);
      for (auto &Plants : AirfieldCrops)
        if (Plants.IsValid())
          Plants->SetVisibility(C.season != 3);
    }
    LastSeason = C.season;
    LastWet = W.wetness;
    auto Apply = [&](UMaterialInstanceDynamic *Mat) {
      Mat->SetScalarParameterValue(TEXT("Wet"), LastWet);
      Mat->SetScalarParameterValue(TEXT("Season"), LastSeason);
    };
    Apply(Facades.Get());
    for (auto &Surface : Lighting.StreetSurfaces)
      Apply(Surface.Get());
  }
  if (FMath::Abs(Seconds - LastWave) > .08)
  {
    LastWave = Seconds;
    for (auto &Surface : Lighting.StreetSurfaces)
      Surface->SetScalarParameterValue(TEXT("Wave"), FMath::Fmod(Seconds, 6283.1853));
  }
}

bool FFlightLandscape::OnAsphalt(double East, double South) const
{
  const FVector2D P(East, South);
  const FIntPoint Cell(FMath::FloorToInt(East / 100), FMath::FloorToInt(South / 100));
  if (const auto *Links = Pavement.Find(Cell))
    for (const auto &Road : *Links)
    {
      const auto AB = Road.B - Road.A;
      const double T = FMath::Clamp(((P - Road.A) | AB) / FMath::Max(AB.SizeSquared(), 1.e-8), 0., 1.);
      if ((P - Road.A - T * AB).SizeSquared() <= FMath::Square(Road.HalfWidth))
        return true;
    }
  return false;
}

void FFlightLandscape::UpdateLighting(const FVector &Eye, float Elevation, double Hours)
{
  // Compare a stable per-pane threshold to the occupied fraction. Unwrap
  // midnight so late-night lights fade continuously through the date change.
  const double H = Hours < 12. ? Hours + 24. : Hours;
  const double Evening = .62 * (1. - FMath::SmoothStep(21., 24.75, H));
  const double EarlyRisers = .18 * FMath::SmoothStep(28.2, 30., H);
  const float Occupancy = (.025 + Evening + EarlyRisers) * (1. - FMath::SmoothStep(-3.f, 8.f, Elevation));
  if (Facades.IsValid())
    Facades->SetScalarParameterValue(TEXT("WindowLight"), Occupancy);
  Lighting.Update(Eye * 100., 1.f - FMath::SmoothStep(-2.f, 3.f, Elevation));
}

bool FFlightLandscape::Load(AFlyingRegionalWorld &Region, const FString &Folder, const FString &Identity)
{
  auto *Template = LoadObject<UMaterialInterface>(nullptr, TEXT("/Game/Flying/FlightLibrary/Flight/"
                                                                "M_FlightSeasonGround.M_FlightSeasonGround"));
  auto *Assets = Region.Assets.Get();
  if (!Assets || !Template || !Assets->VegetationMesh || Assets->ManifestSha256 != Identity ||
      Identity.Len() != 64)
    return false;
  auto *Building = LoadObject<UMaterialInterface>(
      nullptr, TEXT("/Game/Flying/FlightLibrary/Flight/M_FlightSeasonHomes.M_FlightSeasonHomes"));
  if (Building)
    Facades = UMaterialInstanceDynamic::Create(Building, &Region);
  Models[0] = Assets->GrassMesh;
  const FName Names[] = {TEXT("maize"), TEXT("rapeseed"), TEXT("wheat")};
  for (const auto &Batch : Assets->CropBatches)
    for (int I = 0; I < 3; ++I)
      if (Batch.Species == Names[I])
        Models[1 + I] = Batch.Mesh;
  if (!Facades.IsValid() || !Models[0] || !Models[1] || !Models[2] || !Models[3])
    return false;

  TUniquePtr<FArchive> File(IFileManager::Get().CreateFileReader(*(Folder / TEXT("landscape.bin"))));
  TArray<uint8> Bytes;
  if (!File || File->TotalSize() < 28 ||
      !FFileHelper::LoadFileToArray(Bytes, *(Folder / TEXT("surface.bin"))) || Bytes.Num() < 168 ||
      FMemory::Memcmp(Bytes.GetData(), TCHAR_TO_UTF8(*Identity), 64))
    return false;
  FArchive &Data = *File;
  uint8 Header[28], Hash[20];
  Data.Serialize(Header, 28);
  FSHA1::HashBuffer(Bytes.GetData(), Bytes.Num(), Hash);
  if (FMemory::Memcmp(Header, Region.bCatalogScene ? "FLYLAND2" : "LKCTRE10", 8) || FMemory::Memcmp(Header + 8, Hash, 20))
    return false;
  TUniquePtr<FArchive> Night(IFileManager::Get().CreateFileReader(*(Folder / TEXT("night.bin"))));
  if (!Night || !Lighting.Load(Region, *Night, Hash) || !Country.Load(Region, Folder, Hash))
    return false;
  FSection Terrain;
  int32 N = 0, T = 0;
  {
    FMemoryReader Surface(Bytes);
    Surface.Seek(160);
    Surface << N << T;
    if (N < 1 || N > 4000000 || T < 1 || T > 8000000 || Bytes.Num() < 168 + 20 * N + 12 * T)
      return false;
    Terrain.Points.SetNumUninitialized(N);
    Terrain.Faces.SetNumUninitialized(3 * T);
    Terrain.UV.SetNumUninitialized(N);
    Surface.Serialize(Terrain.Points.GetData(), 12 * N);
    Surface.Serialize(Terrain.Faces.GetData(), 12 * T);
    Surface.Serialize(Terrain.UV.GetData(), 8 * N);
    Boundary.SetNumZeroed(4);
  }
  Bytes.Empty();
  int32 Start = 0, First = 0, Trees = 0, Plants = 0;
  for (int32 Tile = 0; Tile < 25; ++Tile)
  {
    int32 V = 0, F = 0, Batches = 0;
    Data << V << F << Batches;
    if (V <= 0 || F <= 0 || Batches < 0 || Batches > 512 || V > N-Start || F > T-First)
      return false;
    // UVs restart on each tile. Only the four exterior tiles own the corners
    // of the full 10 km footprint, in clockwise ESU order.
    if (Tile == 0 || Tile == 4 || Tile == 20 || Tile == 24)
    {
      const int X = Tile % 5 == 4, Y = Tile / 5 == 4;
      const int Corner = Y ? 3-X : X;
      for (int32 I = Start; I < Start+V; ++I)
      {
        if (Terrain.UV[I].X != X || Terrain.UV[I].Y != Y) continue;
        const auto Point = Terrain.Points[I];
        Boundary[Corner] = FVector2D(Point.X, Point.Y);
        break;
      }
    }
    for (int32 I = 0; I < Batches; ++I)
    {
      FSection Houses;
      int32 Count = 0, Faces = 0;
      Data << Count << Faces;
      if (!Houses.Read(Data, Count, Faces) || !Houses.Draw(Region, Facades.Get(), 0, -1, 0, -1, true))
        return false;
    }
    int32 Count = 0;
    Data << Count;
    if (Count < 0 || Count > 200000)
      return false;
    if (Count)
    {
      TArray<FTransform> Instances;
      Instances.Reserve(Count);
      for (int32 I = 0; I < Count; ++I)
      {
        FVector3f P;
        float Angle = 0, Scale = 0;
        Data << P << Angle << Scale;
        if (Data.IsError() || P.ContainsNaN() || !(Scale > 0 && Scale < 4) || !FMath::IsFinite(Angle))
          return false;
        Instances.Emplace(FRotator(0, Angle, 0), FVector(P) * 100., FVector(Scale));
      }
      Country.Forest(Region, Assets->VegetationMesh, Instances);
      Trees += Count;
    }
    static_assert(sizeof(FPlant) == 8);
    int32 Blocks = 0;
    Data << Blocks;
    if (Blocks < 0 || Blocks > 1600)
      return false;
    for (int32 I = 0; I < Blocks; ++I)
    {
      auto &Plot = Plots.AddDefaulted_GetRef();
      Data << Plot.Anchor << Count;
      if (Data.IsError() || Plot.Anchor.ContainsNaN() || Count < 1 || Count > 3125)
        return false;
      Plot.Plants.SetNumUninitialized(Count);
      Data.Serialize(Plot.Plants.GetData(), Count * sizeof(FPlant));
      for (auto &Plant : Plot.Plants)
        if (Plant.Kind >= 4)
          return false;
      Plants += Count;
    }
    auto *Material = UMaterialInstanceDynamic::Create(Template, &Region);
    if (!Material || !ReadCover(Data, *Night, *Material) ||
        !Terrain.Draw(Region, Material, Start, V, First, F))
      return false;
    Lighting.StreetSurfaces.Add(Material);
    Start += V;
    First += F;
  }
  for (int I=0; I<4; ++I)
  {
    const double Edge = (Boundary[(I+1)%4]-Boundary[I]).Size();
    if (!(Edge > 9900 && Edge < 10100)) return false;
  }
  if (!Region.bCatalogScene)
  {
    // Bind the original airport assets in place. The runway and detailed
    // ground use the same local UVs across the 1024 m survey square.
    auto *Airport = UMaterialInstanceDynamic::Create(Template, &Region);
    if (!Airport || Lighting.StreetSurfaces.Num() != 25)
      return false;
    auto *Profile = Lighting.StreetSurfaces[12]->K2_GetTextureParameterValue(TEXT("StreetFootprints"));
    if (!Profile)
      return false;
    Airport->SetTextureParameterValue(TEXT("StreetFootprints"), Profile);
    Airport->SetScalarParameterValue(TEXT("ProfileScale"), 1024.f / 2000.f);
    int Bound = 0;
    TInlineComponentArray<UStaticMeshComponent *> Components(&Region);
    for (auto *Part : Components)
    {
      UStaticMesh *Mesh = Part->GetStaticMesh();
      if (!Mesh)
        continue;
      const auto Name = Mesh->GetFName();
      if (Name == TEXT("SM_Terrain_LKCTRE_Detail") || Name == TEXT("SM_Runway_LKCTRE"))
      {
        Part->SetMaterial(0, Airport);
        ++Bound;
      }
      else if (Name == TEXT("SM_LKCTRE_Buildings"))
        Part->SetMaterial(0, Facades.Get());
      else if (auto *PlantGroup = Cast<UHierarchicalInstancedStaticMeshComponent>(Part))
        for (auto *Model : Models)
          if (Mesh == Model)
            AirfieldCrops.Add(PlantGroup);
    }
    if (Bound != 2 || AirfieldCrops.Num() != 4)
      return false;
    Lighting.StreetSurfaces.Add(Airport);
    Country.Forest(Region, Assets->VegetationMesh, Assets->VegetationInstances);
    UE_LOG(LogTemp, Display, TEXT("LKCTRE seasonal airport: %d surfaces, %d plant groups, %d trees"), Bound,
           AirfieldCrops.Num(), Assets->VegetationInstances.Num());
  }
  int32 Links = 0;
  *Night << Links;
  if (Links < 1 || Links > 500000 || Night->TotalSize() - Night->Tell() != Links * 20)
    return false;
  for (int32 I = 0; I < Links; ++I)
  {
    FVector2f A, B;
    float R;
    *Night << A << B << R;
    if (A.ContainsNaN() || B.ContainsNaN() || !(R > 0 && R <= 10) || A.GetAbsMax() > 8000 ||
        B.GetAbsMax() > 8000)
      return false;
    const FRoad Road{FVector2D(A), FVector2D(B), R};
    for (int X = FMath::FloorToInt((FMath::Min(A.X, B.X) - R) / 100);
         X <= FMath::FloorToInt((FMath::Max(A.X, B.X) + R) / 100); ++X)
      for (int Y = FMath::FloorToInt((FMath::Min(A.Y, B.Y) - R) / 100);
           Y <= FMath::FloorToInt((FMath::Max(A.Y, B.Y) + R) / 100); ++Y)
        Pavement.FindOrAdd(FIntPoint(X, Y)).Add(Road);
  }
  if (Start != N || First != T || Data.IsError() || !Data.AtEnd() || Night->IsError() || !Night->AtEnd())
    return false;
  UE_LOG(LogTemp, Display,
         TEXT("Flight static region ready, 25 tiles, %d outer faces, %d trees, "
              "%d plants"),
         T, Trees, Plants);
  return true;
}

void FFlightLandscape::Update(AFlyingRegionalWorld &Region, const FVector &Eye)
{
  // Switch only the representation. All roots are in RAM, the canopy shader
  // takes over before the last 3D plants fade at 120/155 metres.
  if (FVector::DistSquared(Eye, LastEye) < 100.)
    return;
  LastEye = Eye;
  for (auto &Plot : Plots)
  {
    const double Distance2 = FVector::DistSquared(Eye, FVector(Plot.Anchor));
    if (Plot.Visible && (LastSeason == 3 || Distance2 > 260. * 260.))
    {
      for (auto &Group : Plot.Groups)
        if (Group.IsValid())
        {
          Group->ClearInstances();
          Pool.Add(Group);
          Group.Reset();
        }
      Plot.Visible = false;
    }
    if (LastSeason == 3 || Plot.Visible || Distance2 > 225. * 225.)
      continue;
    Plot.Visible = true;
    TArray<FTransform> Items[4];
    for (const FPlant &P : Plot.Plants)
    {
      FRandomStream R(P.Seed + 256 * int32(P.X));
      const double W = P.Kind ? R.FRandRange(.86f, 1.24f) : R.FRandRange(.48f, .98f);
      const FVector Scale =
          P.Kind ? FVector(W, R.FRandRange(.86f, 1.24f), R.FRandRange(.8f, 1.22f)) : FVector(W);
      Items[P.Kind].Emplace(FRotator(0, R.FRand() * 360., 0),
                            FVector(Plot.Anchor) * 100. + FVector(P.X, P.Y, P.Z), Scale);
    }
    for (int32 K = 0; K < 4; ++K)
    {
      if (Items[K].IsEmpty())
        continue;
      auto *Group = Pool.IsEmpty() ? nullptr : Pool.Pop().Get();
      if (!Group)
      {
        Group = Visual<UHierarchicalInstancedStaticMeshComponent>(Region);
        Group->SetCastShadow(false);
      }
      Plot.Groups[K] = Group;
      Group->SetStaticMesh(Models[K]);
      Group->SetCullDistances(K ? 8500 : 6000, K ? 15500 : 12000);
      Group->AddInstances(Items[K], false, false);
      if (!Group->IsRegistered())
        Group->RegisterComponent();
    }
  }
}
