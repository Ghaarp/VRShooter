using UnrealBuildTool;

public class PalmPoseEditor : ModuleRules
{
	public PalmPoseEditor(ReadOnlyTargetRules Target) : base(Target)
	{
		PCHUsage = PCHUsageMode.UseExplicitOrSharedPCHs;
		PrivateIncludePaths.Add("VRShooter");
		PrivateDependencyModuleNames.AddRange(new[] {
			"Core", "CoreUObject", "Engine", "VRShooter", "AnimGraphRuntime", "AnimGraph",
			"BlueprintGraph", "Kismet", "UnrealEd", "PropertyEditor", "Slate", "SlateCore", "InputCore",
			"EnhancedInput", "AssetRegistry", "ContentBrowser", "DeveloperSettings", "EditorFramework"
		});
	}
}
