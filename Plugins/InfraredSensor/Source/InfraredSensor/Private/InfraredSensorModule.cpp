#include "InfraredSensorModule.h"

#define LOCTEXT_NAMESPACE "FInfraredSensorModule"

DEFINE_LOG_CATEGORY(LogInfraredSensor);

void FInfraredSensorModule::StartupModule()
{
	// The virtual shader path /Plugin/InfraredSensor is mapped by the InfraredSensorShaders
	// module, which loads at PostConfigInit, before any material that includes it.
}

void FInfraredSensorModule::ShutdownModule()
{
}

#undef LOCTEXT_NAMESPACE

IMPLEMENT_MODULE(FInfraredSensorModule, InfraredSensor)
