// Copyright DreamMoon. All Rights Reserved.

using UnrealBuildTool;

public class DstSkillProbe : ModuleRules
{
	public DstSkillProbe(ReadOnlyTargetRules Target) : base(Target)
	{
		PCHUsage = PCHUsageMode.UseExplicitOrSharedPCHs;
		PrivateDependencyModuleNames.AddRange(new string[]
		{
			"Core", "CoreUObject", "Engine", "GameplayTags", "GameplayTasks", "GameplayAbilities",
			"StateTreeModule", "DreamStateTreeCompiler", "DreamStateTreeLang", "Projects", "AssetRegistry",
		});
	}
}
