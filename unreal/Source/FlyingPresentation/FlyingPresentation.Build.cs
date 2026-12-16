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
            "SlateCore",
            "AssetRegistry"
        });

        string RepositoryRoot = Path.GetFullPath(Path.Combine(ModuleDirectory, "..", "..", ".."));
        PrivateIncludePaths.Add(Path.Combine(RepositoryRoot, "core_sim", "include"));
        PrivateIncludePaths.Add(Path.Combine(RepositoryRoot, "geo_terrain", "include"));

        PrivateDefinitions.Add("FLYING_PRESENTATION_OFFLINE_ONLY=1");
    }
}
