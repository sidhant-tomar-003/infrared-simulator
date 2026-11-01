#pragma once

#include "CoreMinimal.h"
#include "Engine/DeveloperSettings.h"
#include "IRSensorSettings.generated.h"

class UDataTable;

/**
 * Shared project settings for the plugin (docs/design.md section 8.1), under Project Settings,
 * Plugins, IR Sensor. Saved to Config/DefaultGame.ini, section
 * [/Script/InfraredSensor.IRSensorSettings], which is committed. Defaults are the C++
 * initializers below. Recording settings (output root, encoder) join in Phase 5.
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

	/** MaxRenderMegapixels as a pixel count. */
	int64 GetMaxRenderPixels() const;

	/** The preset table, loaded on first use; null when it is missing. */
	UDataTable* LoadSensorPresetTable() const;
};
