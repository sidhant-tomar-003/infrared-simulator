#pragma once

#include "CoreMinimal.h"
#include "Engine/DeveloperSettings.h"
#include "IREncoding.h" // EIREncodePreset
#include "IRSensorSettings.generated.h"

class UDataTable;

/**
 * Shared project settings for the plugin (docs/design.md section 8.1), under Project Settings,
 * Plugins, IR Sensor. Saved to Config/DefaultGame.ini, section
 * [/Script/InfraredSensor.IRSensorSettings], which is committed. Defaults are the C++
 * initializers below. Machine-local settings (the encoder executable) are in
 * UIRSensorLocalSettings.
 */
UCLASS(config = Game, defaultconfig, meta = (DisplayName = "IR Sensor"))
class INFRAREDSENSOR_API UIRSensorSettings : public UDeveloperSettings
{
	GENERATED_BODY()

public:
	UIRSensorSettings();

	/**
	 * Largest render resolution a sensor may use, in megapixels (detector pixels times k
	 * squared). When a sensor's detector and supersample factor exceed it, the factor drops to
	 * the largest value that fits (docs/design.md section 2.2). 12 MP keeps video memory within
	 * the 8 GB reference GPU.
	 */
	UPROPERTY(config, EditAnywhere, Category = "Performance", meta = (ClampMin = "0.25", ClampMax = "64.0"))
	float MaxRenderMegapixels = 12.0f;

	/** Sensor preset table (FIRSensorPresetRow), imported from Data/Sensors/SensorPresets.csv. */
	UPROPERTY(config, EditAnywhere, Category = "Presets", meta = (RequiredAssetDataTags = "RowStructure=/Script/InfraredSensor.IRSensorPresetRow"))
	TSoftObjectPtr<UDataTable> SensorPresetTable;

	/**
	 * Folder that receives recordings (docs/design.md section 6.4). A relative path is relative to
	 * the project folder; empty uses Saved/IRRecordings. Git ignores Saved/ and any folder named
	 * IRRecordings; a folder elsewhere in the repository would show up as untracked files.
	 */
	UPROPERTY(config, EditAnywhere, Category = "Recording")
	FString OutputRoot;

	/** Frames rendered before a recording's first written frame, so texture streaming and caches settle. */
	UPROPERTY(config, EditAnywhere, Category = "Recording", meta = (ClampMin = "0", ClampMax = "600"))
	int32 WarmupFrames = 30;

	/** Write the radiometric EXR next to the display PNG. */
	UPROPERTY(config, EditAnywhere, Category = "Recording")
	bool bWriteRadiometric = true;

	/**
	 * Frames per sensor copied from the GPU but not yet written to disk. More absorbs a slow disk;
	 * each holds one frame of both targets in memory.
	 */
	UPROPERTY(config, EditAnywhere, Category = "Recording", meta = (ClampMin = "1", ClampMax = "16"))
	int32 FramesInFlight = 4;

	/**
	 * Video encoding of each sensor's display sequence after a render-mode recording
	 * (docs/design.md section 6.5). Off records image sequences only; the radiometric EXRs are
	 * never encoded. The encoder executable is a local setting (UIRSensorLocalSettings).
	 */
	UPROPERTY(config, EditAnywhere, Category = "Encoding")
	EIREncodePreset EncodePreset = EIREncodePreset::H264;

	/**
	 * Encoder arguments of the Custom preset, run in the sensor's folder. Tokens: {rate} (the
	 * sensor's frame rate), {start} (first frame index), {frames} (frame count), {sensor}
	 * (frame file prefix), {output} (<sensor>.<CustomEncodeExtension>).
	 */
	UPROPERTY(config, EditAnywhere, Category = "Encoding", meta = (EditCondition = "EncodePreset == EIREncodePreset::Custom"))
	FString CustomEncodeArguments;

	/** Output file extension of the Custom preset, without a dot. */
	UPROPERTY(config, EditAnywhere, Category = "Encoding", meta = (EditCondition = "EncodePreset == EIREncodePreset::Custom"))
	FString CustomEncodeExtension = TEXT("mp4");

	/** The encoder argument template and output extension of EncodePreset (the Custom settings for Custom). */
	FString GetEncodeArguments() const;
	FString GetEncodeExtension() const;

	/** OutputRoot as an absolute path. */
	FString GetOutputRoot() const;

	/** MaxRenderMegapixels as a pixel count. */
	int64 GetMaxRenderPixels() const;

	/** The preset table, loaded on first use; null when it is missing. */
	UDataTable* LoadSensorPresetTable() const;
};
