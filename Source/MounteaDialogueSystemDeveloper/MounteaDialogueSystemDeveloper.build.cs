using UnrealBuildTool;

public class MounteaDialogueSystemDeveloper : ModuleRules
{
	public MounteaDialogueSystemDeveloper(ReadOnlyTargetRules Target) : base(Target)
	{
		PCHUsage = PCHUsageMode.UseExplicitOrSharedPCHs;
		bLegacyPublicIncludePaths = false;
		CppCompileWarningSettings.ShadowVariableWarningLevel = WarningLevel.Error;

		// Everything used by headers in Public, so other modules only need to depend on this one.
		PublicDependencyModuleNames.AddRange
		(
			new string[]
			{
				"BlueprintGraph",
				"Core",
				"CoreUObject",
				"Engine",
				"Projects"
			}
		);

		PrivateDependencyModuleNames.AddRange
		(
			new string[]
			{
				"MounteaDialogueSystem",
				"Slate",
				"SlateCore"
			}
		);

		if (Target.bBuildEditor)
		{
			PrivateDependencyModuleNames.AddRange
			(
				new string[]
				{
					"ApplicationCore",
					"EditorStyle",
					"GraphEditor",
					"UnrealEd"
				}
			);
		}
	}
}