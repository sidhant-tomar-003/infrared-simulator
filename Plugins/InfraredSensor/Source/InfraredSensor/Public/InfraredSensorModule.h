#pragma once

#include "CoreMinimal.h"
#include "Modules/ModuleManager.h"

/** Log category for the plugin. */
INFRAREDSENSOR_API DECLARE_LOG_CATEGORY_EXTERN(LogInfraredSensor, Log, All);

/**
 * Infrared Sensor plugin module. On startup it maps the plugin's Shaders folder to a
 * virtual shader path so material Custom nodes can include the IR post-process HLSL.
 */
class FInfraredSensorModule : public IModuleInterface
{
public:
	virtual void StartupModule() override;
	virtual void ShutdownModule() override;
};
