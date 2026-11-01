#pragma once

#include "CoreMinimal.h"
#include "GameFramework/Actor.h"
#include "InfraredSensorActor.generated.h"

class UIRSensorComponent;

/**
 * Placeable infrared sensor: a thin wrapper whose root is a UIRSensorComponent, which holds all
 * sensor logic and parameters (docs/design.md section 1.3). To put a sensor on a vehicle,
 * gimbal, or pawn, add a UIRSensorComponent to that rig instead.
 */
UCLASS(meta = (DisplayName = "IR Sensor"))
class INFRAREDSENSOR_API AInfraredSensor : public AActor
{
	GENERATED_BODY()

public:
	AInfraredSensor();

	UFUNCTION(BlueprintPure, Category = "IR Sensor")
	UIRSensorComponent* GetSensorComponent() const
	{
		return SensorComponent;
	}

protected:
	UPROPERTY(VisibleAnywhere, BlueprintReadOnly, Category = "IR Sensor")
	TObjectPtr<UIRSensorComponent> SensorComponent;
};
