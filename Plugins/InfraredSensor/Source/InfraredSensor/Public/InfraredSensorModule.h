#pragma once

#include "CoreMinimal.h"
#include "Modules/ModuleManager.h"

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
