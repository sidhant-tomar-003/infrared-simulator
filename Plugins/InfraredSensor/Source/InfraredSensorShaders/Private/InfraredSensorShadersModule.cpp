#include "Interfaces/IPluginManager.h"
#include "Misc/Paths.h"
#include "Modules/ModuleManager.h"
#include "ShaderCore.h"

/**
 * Maps the plugin's Shaders folder to the virtual shader path /Plugin/InfraredSensor, so that
 * material Custom nodes can include, for example, "/Plugin/InfraredSensor/IRSignal.ush".
 *
 * This is its own module, loaded at PostConfigInit, because the mapping must exist before any
 * material that includes these files is loaded. Mapped from the InfraredSensor module (loading
 * phase Default), it came too late: the materials were already loaded, and a material loaded
 * without the mapping drops the include from its cached data, so edits to the .ush file no
 * longer invalidate its shaders.
 */
class FInfraredSensorShadersModule : public IModuleInterface
{
public:
	virtual void StartupModule() override
	{
		const TSharedPtr<IPlugin> Plugin = IPluginManager::Get().FindPlugin(TEXT("InfraredSensor"));
		if (Plugin.IsValid())
		{
			AddShaderSourceDirectoryMapping(TEXT("/Plugin/InfraredSensor"), FPaths::Combine(Plugin->GetBaseDir(), TEXT("Shaders")));
		}
	}
};

IMPLEMENT_MODULE(FInfraredSensorShadersModule, InfraredSensorShaders)
