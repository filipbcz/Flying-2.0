using System.IO;
using UnrealBuildTool;

public class FlyingPresentation : ModuleRules
{
    public FlyingPresentation(ReadOnlyTargetRules Target) : base(Target)
    {
        PCHUsage = PCHUsageMode.UseExplicitOrSharedPCHs;
        CppStandard = CppStandardVersion.Cpp20;
        bEnableExceptions = true;
        bUseUnity = false;

        PublicDependencyModuleNames.AddRange(new[]
        {
            "Core",
            "CoreUObject",
            "Engine",
            "FlyingCoreSimBridge",
            "CesiumRuntime",
            "ProceduralMeshComponent",
            "InputCore",
            "UMG"
        });

        PrivateDependencyModuleNames.AddRange(new[]
        {
            "AudioMixer",
            "Json",
            "JsonUtilities",
            "Projects",
            "SQLiteCore",
            "RenderCore",
            "Slate",
            "SlateCore",
            "AssetRegistry"
        });

        string RepositoryRoot = Path.GetFullPath(Path.Combine(ModuleDirectory, "..", "..", ".."));
        PrivateIncludePaths.Add(Path.Combine(RepositoryRoot, "core_sim", "include"));
        PrivateIncludePaths.Add(Path.Combine(RepositoryRoot, "geo_terrain", "include"));

        if (Target.Platform == UnrealTargetPlatform.Win64)
        {
            PublicSystemLibraries.Add("winhttp.lib");
        }
        if (Target.Type == TargetType.Game)
        {
            string CatalogRoot = Path.Combine(RepositoryRoot, "unreal", "Config", "Locations");
            if (File.Exists(Path.Combine(CatalogRoot, "catalog.json")))
            {
                RuntimeDependencies.Add("$(ProjectDir)/Config/Locations/...", StagedFileType.NonUFS);
            }
            RuntimeDependencies.Add("$(ProjectDir)/core_sim/aircraft/flying_trainer_one/aircraft-config.json",
                Path.Combine(RepositoryRoot, "core_sim", "aircraft", "flying_trainer_one", "aircraft-config.json"),
                StagedFileType.NonUFS);
        }
        PrivateDefinitions.Add("FLYING_PRESENTATION_OFFLINE_ONLY=1");
    }
}
