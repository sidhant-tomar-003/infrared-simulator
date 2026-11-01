#pragma once

#include "CoreMinimal.h"
#include "UObject/Interface.h"
#include "IRFrameSink.generated.h"

struct FIRSensorFrame;

UINTERFACE(MinimalAPI, meta = (CannotImplementInterfaceInBlueprint))
class UIRFrameSink : public UInterface
{
	GENERATED_BODY()
};

/**
 * Consumer of sensor frames (docs/design.md section 6.3). A sink registers with a sensor
 * (UIRSensorComponent::AddFrameSink) and is called on the game thread after each frame is
 * queued for rendering, in registration order. Implemented by the display widget
 * (UIRDisplayWidget); the disk sink follows in Phase 5.
 */
class INFRAREDSENSOR_API IIRFrameSink
{
	GENERATED_BODY()

public:
	virtual void OnSensorFrame(const FIRSensorFrame& Frame) = 0;
};
