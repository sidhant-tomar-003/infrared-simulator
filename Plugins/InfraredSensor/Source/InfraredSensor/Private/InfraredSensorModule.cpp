#include "InfraredSensorModule.h"

#include "Interfaces/IPluginManager.h"
#include "Misc/Paths.h"
#include "ShaderCore.h"

#define LOCTEXT_NAMESPACE "FInfraredSensorModule"

DEFINE_LOG_CATEGORY(LogInfraredSensor);

void FInfraredSensorModule::StartupModule()
{
	// Map <Plugin>/Shaders to the virtual path /Plugin/InfraredSensor so that material
	// Custom nodes can include, for example, "/Plugin/InfraredSensor/IRSignal.ush".
	const TSharedPtr<IPlugin> Plugin = IPluginManager::Get().FindPlugin(TEXT("InfraredSensor"));
	if (Plugin.IsValid())
	{
		const FString ShaderDir = FPaths::Combine(Plugin->GetBaseDir(), TEXT("Shaders"));
		AddShaderSourceDirectoryMapping(TEXT("/Plugin/InfraredSensor"), ShaderDir);
	}
}

void FInfraredSensorModule::ShutdownModule()
{
}

#undef LOCTEXT_NAMESPACE

IMPLEMENT_MODULE(FInfraredSensorModule, InfraredSensor)
