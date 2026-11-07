#pragma once

#include "CoreMinimal.h"
#include "Modules/ModuleManager.h"

/** Log category for the plugin. */
INFRAREDSENSOR_API DECLARE_LOG_CATEGORY_EXTERN(LogInfraredSensor, Log, All);

/**
 * Infrared Sensor plugin runtime module. The virtual shader path for the plugin's HLSL is
 * mapped by the separate InfraredSensorShaders module, which loads earlier.
 */
class FInfraredSensorModule : public IModuleInterface
{
public:
	virtual void StartupModule() override;
	virtual void ShutdownModule() override;
};
