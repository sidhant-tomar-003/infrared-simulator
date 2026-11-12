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
			"ImageCore", // FImage, for reading recordings back in tests
			"ImageWrapper", // EImageFormat; decoding recordings in tests
			"ImageWriteQueue", // asynchronous PNG and EXR writing (disk sink)
			"InputCore", // EKeys, for the input mapping asset test
			"Json", // manifest.json
			"LevelSequence", // the recorder's sequence player
			"MovieScene", // playback positions; FTrackInstancePropertyBindings for the Sequencer write-through test
			"RenderCore",
			"RHI",
			"Projects",
			"Slate",
			"SlateCore"
		});
	}
}
