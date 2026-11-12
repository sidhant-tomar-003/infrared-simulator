using UnrealBuildTool;

public class InfraredSensor : ModuleRules
{
	public InfraredSensor(ReadOnlyTargetRules Target) : base(Target)
	{
		PCHUsage = PCHUsageMode.UseExplicitOrSharedPCHs;

		PublicDependencyModuleNames.AddRange(new string[]
		{
			"Core",
			"DeveloperSettings", // IRSensorSettings.h derives from UDeveloperSettings
			"UMG"                // IRDisplayWidget.h derives from UUserWidget
		});

		PrivateDependencyModuleNames.AddRange(new string[]
		{
			"CoreUObject",
			"Engine",
			"EnhancedInput",
			"InputCore", // EKeys, for the input mapping asset test
			"MovieScene", // FTrackInstancePropertyBindings, for the Sequencer write-through test
			"RenderCore",
			"RHI",
			"Projects",
			"Slate",
			"SlateCore"
		});
	}
}
