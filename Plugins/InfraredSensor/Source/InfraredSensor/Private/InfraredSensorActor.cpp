#include "InfraredSensorActor.h"
#include "IRSensorComponent.h"

#include "Components/ArrowComponent.h"

AInfraredSensor::AInfraredSensor()
{
	// The component ticks; the actor has nothing to do per frame.
	PrimaryActorTick.bCanEverTick = false;

	SensorComponent = CreateDefaultSubobject<UIRSensorComponent>(TEXT("SensorComponent"));
	RootComponent = SensorComponent;

#if WITH_EDITORONLY_DATA
	// Editor-only marker along the viewing direction (+X); the sensor has no geometry of its own.
	if (UArrowComponent* Arrow = CreateEditorOnlyDefaultSubobject<UArrowComponent>(TEXT("ViewDirection")))
	{
		Arrow->SetupAttachment(SensorComponent);
		Arrow->ArrowColor = FColor(255, 96, 0);
		Arrow->bIsScreenSizeScaled = true;
	}
#endif
}
