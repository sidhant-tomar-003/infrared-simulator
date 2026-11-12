#pragma once

#include "CoreMinimal.h"
#include "Subsystems/WorldSubsystem.h"
#include "IRSimClockSubsystem.generated.h"

/**
 * Simulation clock (docs/design.md section 5.1). Every time-dependent part of the sensor reads
 * this clock, never the wall clock, so the output at a given simulation time does not depend on
 * the render rate. In realtime mode simulation time is the world's time, which stops while the
 * game is paused and follows time dilation. While a fixed-step time step is installed
 * (UIRFixedStepTimeStep, recording), simulation time is its step count times its interval,
 * starting at 0 on the first step.
 */
UCLASS()
class INFRAREDSENSOR_API UIRSimClockSubsystem : public UWorldSubsystem
{
	GENERATED_BODY()

public:
	/** Simulation time in seconds. */
	UFUNCTION(BlueprintPure, Category = "IR Sensor|Clock")
	double GetSimTimeSeconds() const;

	/** Whether simulation time comes from an installed fixed-step time step. */
	UFUNCTION(BlueprintPure, Category = "IR Sensor|Clock")
	bool IsFixedStep() const;

	/** Frame index of a sensor running at FrameRateHz: floor(SimTime * FrameRateHz), see FIRTiming. */
	int64 GetFrameIndex(double FrameRateHz) const;
};
