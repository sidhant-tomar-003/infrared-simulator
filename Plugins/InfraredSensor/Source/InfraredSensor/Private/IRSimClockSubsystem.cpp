#include "IRSimClockSubsystem.h"

#include "IRMath.h"

#include "Engine/World.h"

double UIRSimClockSubsystem::GetSimTimeSeconds() const
{
	const UWorld* World = GetWorld();
	return World ? static_cast<double>(World->GetTimeSeconds()) : 0.0;
}

int64 UIRSimClockSubsystem::GetFrameIndex(double FrameRateHz) const
{
	return FIRTiming::FrameIndex(GetSimTimeSeconds(), FrameRateHz);
}
