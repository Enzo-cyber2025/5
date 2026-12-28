using UnrealBuildTool;

public class F1_3GHz : ModuleRules
{
	public F1_3GHz(ReadOnlyTargetRules Target) : base(Target)
	{
		PCHUsage = ModuleRules.PCHUsageMode.UseExplicitOrSharedPCHs;

		PublicDependencyModuleNames.AddRange(
			new string[]
			{
				"Core",
				"CoreUObject",
				"Engine",
				"InputCore"
			}
		);

		PrivateDependencyModuleNames.AddRange(
			new string[]
			{
				// DrawDebugHelpers / SplineComponent / SpringArm vivem no Engine.
			}
		);
	}
}
