using UnrealBuildTool;

public class EcoForgeNPCStudio : ModuleRules
{
    public EcoForgeNPCStudio(ReadOnlyTargetRules Target) : base(Target)
    {
        PCHUsage = PCHUsageMode.UseExplicitOrSharedPCHs;
        PrivateDependencyModuleNames.AddRange(new string[] {
            "LevelEditor", "EditorInteractiveToolsFramework", "InteractiveToolsFramework",
            "NavigationSystem", "Core", "CoreUObject", "Engine", "Json", "Slate", "SlateCore", "ApplicationCore",
            "EcoForge", "GameplayTags", "GameplayTagsEditor", "UnrealEd", "AppFramework", "AssetRegistry", "PropertyEditor", "ActorPickerMode", "PythonScriptPlugin", "WorkspaceMenuStructure", "InputCore"
        });
    }
}
