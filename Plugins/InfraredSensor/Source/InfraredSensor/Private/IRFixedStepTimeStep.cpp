#include "IRFixedStepTimeStep.h"
#include "InfraredSensorModule.h"
#include "IRMath.h"

#include "Engine/Engine.h"
#include "Engine/World.h"
#include "HAL/IConsoleManager.h"
#include "Misc/App.h"

UIRFixedStepTimeStep* UIRFixedStepTimeStep::Install(double InRateHz)
{
	if (!GEngine || !FMath::IsFinite(InRateHz))
	{
		return nullptr;
	}

	UEngineCustomTimeStep* Current = GEngine->GetCustomTimeStep();
	UEngineCustomTimeStep* Previous = Current;
	if (UIRFixedStepTimeStep* Existing = Cast<UIRFixedStepTimeStep>(Current))
	{
		// Replace an installed fixed step, keeping what it would have restored.
		Previous = Existing->PreviousTimeStep;
	}

	UIRFixedStepTimeStep* TimeStep = NewObject<UIRFixedStepTimeStep>(GEngine);
	TimeStep->RateHz = FMath::Clamp(InRateHz, MinRateHz, MaxRateHz);
	TimeStep->PreviousTimeStep = Previous;
	if (!GEngine->SetCustomTimeStep(TimeStep))
	{
		UE_LOG(LogInfraredSensor, Warning, TEXT("Fixed-step time step at %.3f Hz could not be installed."), TimeStep->RateHz);
		GEngine->SetCustomTimeStep(Previous);
		return nullptr;
	}
	UE_LOG(LogInfraredSensor, Display, TEXT("Fixed-step time at %.3f Hz installed: simulation time now counts steps."), TimeStep->RateHz);
	return TimeStep;
}

UIRFixedStepTimeStep* UIRFixedStepTimeStep::GetActive()
{
	return GEngine ? Cast<UIRFixedStepTimeStep>(GEngine->GetCustomTimeStep()) : nullptr;
}

void UIRFixedStepTimeStep::Uninstall()
{
	if (GEngine && GEngine->GetCustomTimeStep() == this)
	{
		GEngine->SetCustomTimeStep(PreviousTimeStep);
		UE_LOG(LogInfraredSensor, Display, TEXT("Fixed-step time removed after %lld steps (%.3f s of simulation time)."), StepIndex + 1, GetSimTimeSeconds());
	}
	PreviousTimeStep = nullptr;
}

double UIRFixedStepTimeStep::GetSimTimeSeconds() const
{
	return FIRTiming::StepTime(StepIndex, RateHz);
}

bool UIRFixedStepTimeStep::Initialize(UEngine* InEngine)
{
	StepIndex = -1;
	bInitialized = true;
	WorldCleanupHandle = FWorldDelegates::OnWorldCleanup.AddUObject(this, &UIRFixedStepTimeStep::OnWorldCleanup);
	return true;
}

void UIRFixedStepTimeStep::Shutdown(UEngine* InEngine)
{
	FWorldDelegates::OnWorldCleanup.Remove(WorldCleanupHandle);
	WorldCleanupHandle.Reset();
	bInitialized = false;
}

void UIRFixedStepTimeStep::OnWorldCleanup(UWorld* World, bool bSessionEnded, bool bCleanupResources)
{
	// A play session (Play-in-Editor or a game) ended: return the engine to its own time.
	if (World && World->IsPlayInEditor() && bSessionEnded)
	{
		Uninstall();
	}
}

void UIRFixedStepTimeStep::AdvanceStep()
{
	++StepIndex;
	if (StepsToLog > 0)
	{
		--StepsToLog;
		UE_LOG(LogInfraredSensor, Display, TEXT("Fixed step %lld: simulation time %.9f s"), StepIndex, GetSimTimeSeconds());
	}
}

bool UIRFixedStepTimeStep::UpdateTimeStep(UEngine* InEngine)
{
	// Same sequence as UMoviePipelineCustomTimeStep: last time, then a fixed delta, without
	// waiting for the wall clock.
	FApp::UpdateLastTime();
	FApp::SetDeltaTime(1.0 / RateHz);
	FApp::SetCurrentTime(FApp::GetCurrentTime() + FApp::GetDeltaTime());
	if (!bManualStepping)
	{
		// Under manual stepping the owner counts the steps (SetManualStepping).
		AdvanceStep();
	}

	// False: the engine does not run its own time step, which would overwrite these timings.
	return false;
}

ECustomTimeStepSynchronizationState UIRFixedStepTimeStep::GetSynchronizationState() const
{
	return bInitialized ? ECustomTimeStepSynchronizationState::Synchronized : ECustomTimeStepSynchronizationState::Closed;
}

namespace
{
/** IR.FixedStep <RateHz> installs fixed-step time; IR.FixedStep 0 removes it; IR.FixedStep with no argument reports. */
FAutoConsoleCommand FixedStepCommand(
	TEXT("IR.FixedStep"),
	TEXT("IR.FixedStep <RateHz> [LogSteps]: run the engine in fixed-step time at RateHz (0 restores realtime). With no argument, reports the state."),
	FConsoleCommandWithArgsDelegate::CreateLambda([](const TArray<FString>& Args)
		{
			UIRFixedStepTimeStep* Active = UIRFixedStepTimeStep::GetActive();
			if (Args.Num() == 0)
			{
				if (Active)
				{
					UE_LOG(LogInfraredSensor, Display, TEXT("Fixed-step time at %.3f Hz: step %lld, simulation time %.9f s."), Active->GetRateHz(), Active->GetStepIndex(), Active->GetSimTimeSeconds());
				}
				else
				{
					UE_LOG(LogInfraredSensor, Display, TEXT("Realtime: simulation time follows the world's time."));
				}
				return;
			}
			const double Rate = FCString::Atod(*Args[0]);
			if (Rate <= 0.0)
			{
				if (Active)
				{
					Active->Uninstall();
				}
				return;
			}
			if (UIRFixedStepTimeStep* Installed = UIRFixedStepTimeStep::Install(Rate))
			{
				if (Args.Num() > 1)
				{
					Installed->LogNextSteps(FCString::Atoi(*Args[1]));
				}
			} }));
} // namespace
