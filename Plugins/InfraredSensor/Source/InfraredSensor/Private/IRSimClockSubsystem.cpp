#include "IRSimClockSubsystem.h"

#include "IRFixedStepTimeStep.h"
#include "IRMath.h"

#include "Engine/World.h"

double UIRSimClockSubsystem::GetSimTimeSeconds() const
{
	if (const UIRFixedStepTimeStep* FixedStep = UIRFixedStepTimeStep::GetActive())
	{
		return FixedStep->GetSimTimeSeconds();
	}
	const UWorld* World = GetWorld();
	return World ? static_cast<double>(World->GetTimeSeconds()) : 0.0;
}

bool UIRSimClockSubsystem::IsFixedStep() const
{
	return UIRFixedStepTimeStep::GetActive() != nullptr;
}

int64 UIRSimClockSubsystem::GetFrameIndex(double FrameRateHz) const
{
	return FIRTiming::FrameIndex(GetSimTimeSeconds(), FrameRateHz);
}
