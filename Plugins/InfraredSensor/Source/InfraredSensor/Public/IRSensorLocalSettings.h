#pragma once

#include "CoreMinimal.h"
#include "Engine/DeveloperSettings.h"
#include "IRSensorLocalSettings.generated.h"

/**
 * Machine-local settings of the plugin (docs/design.md section 8.1), under Editor Preferences,
 * Plugins, IR Sensor (Local). Saved per user under Saved/Config, which git ignores, so a path
 * that differs between machines never reaches the repository.
 */
UCLASS(config = EditorPerProjectUserSettings, meta = (DisplayName = "IR Sensor (Local)"))
class INFRAREDSENSOR_API UIRSensorLocalSettings : public UDeveloperSettings
{
	GENERATED_BODY()

public:
	UIRSensorLocalSettings();

	/**
	 * Video encoder for recordings (docs/design.md section 6.5): a full path, or a bare name
	 * looked up on PATH. The default finds ffmpeg on PATH.
	 */
	UPROPERTY(config, EditAnywhere, Category = "Encoding")
	FString EncoderExecutable = TEXT("ffmpeg");
};
