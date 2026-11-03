using UnrealBuildTool;

public class InfraredSensorShaders : ModuleRules
{
	public InfraredSensorShaders(ReadOnlyTargetRules Target) : base(Target)
	{
		PCHUsage = PCHUsageMode.UseExplicitOrSharedPCHs;

		PrivateDependencyModuleNames.AddRange(new string[]
		{
			"Core",
			"Projects",  // IPluginManager
			"RenderCore" // AddShaderSourceDirectoryMapping
		});
	}
}
