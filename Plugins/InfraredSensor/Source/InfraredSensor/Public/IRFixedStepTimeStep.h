#pragma once

#include "CoreMinimal.h"
#include "Engine/EngineCustomTimeStep.h"
#include "IRFixedStepTimeStep.generated.h"

/**
 * Fixed-step time for recording (docs/design.md section 5.2, FR-32). While installed as the
 * engine's custom time step, every engine frame advances time by exactly one interval at the
 * output rate and never waits for the wall clock, so the simulation runs as fast as the frames
 * render. Simulation time is counted in steps (step index times interval), which is exact,
 * rather than summed from single-precision world deltas; UIRSimClockSubsystem reads it while
 * the time step is installed. Time starts at 0 on the first frame after installation.
 *
 * Movie Render Queue drives time the same way (UMoviePipelineCustomTimeStep). The time step
 * removes itself when a Play-in-Editor session ends, so the editor never stays in fixed-step
 * time.
 */
UCLASS()
class INFRAREDSENSOR_API UIRFixedStepTimeStep : public UEngineCustomTimeStep
{
	GENERATED_BODY()

public:
	/** Lowest and highest output rates, in hertz. */
	static constexpr double MinRateHz = 1.0;
	static constexpr double MaxRateHz = 240.0;

	/**
	 * Installs a fixed-step time step at RateHz (clamped to [MinRateHz, MaxRateHz]) as the engine's
	 * custom time step, replacing an installed one of this class, and remembers any other one to
	 * restore on Uninstall. Returns the installed time step, or null without an engine or for a
	 * non-finite rate.
	 */
	static UIRFixedStepTimeStep* Install(double RateHz);

	/** The installed fixed-step time step, or null when the engine runs on its own time. */
	static UIRFixedStepTimeStep* GetActive();

	/** Restores the custom time step that was installed before this one (usually none). */
	void Uninstall();

	double GetRateHz() const
	{
		return RateHz;
	}

	/** Steps completed since installation: 0 on the first frame after installation, -1 before it. */
	int64 GetStepIndex() const
	{
		return StepIndex;
	}

	/** Simulation time in seconds: the step index times the interval (0 before the first step). */
	double GetSimTimeSeconds() const;

	/** Logs the step index and simulation time of the next Count steps, for checking by hand. */
	void LogNextSteps(int32 Count)
	{
		StepsToLog = FMath::Max(0, Count);
	}

	/**
	 * Makes the current step step 0, so simulation time restarts at 0 on this frame. The
	 * recorder calls it on the frame after its warm-up, so a recording's first frame is frame 0
	 * however many frames ran before it.
	 */
	void RestartAtZero()
	{
		StepIndex = 0;
	}

	/**
	 * Manual stepping: engine frames still get the fixed delta, but the step count advances only
	 * through AdvanceStep. The recorder uses it to count the frames its world actually ticks, so
	 * a frame in which the play world does not tick its actors (the game paused, for example)
	 * does not consume a step. Tests use it to step a world they tick without
	 * the engine loop. Off by default, when every engine frame is a step.
	 */
	void SetManualStepping(bool bManual)
	{
		bManualStepping = bManual;
	}

	bool IsManualStepping() const
	{
		return bManualStepping;
	}

	/** Advances the step count by one. Called by UpdateTimeStep each engine frame, or by the owner under manual stepping. */
	void AdvanceStep();

	// UEngineCustomTimeStep
	virtual bool Initialize(UEngine* InEngine) override;
	virtual void Shutdown(UEngine* InEngine) override;
	virtual bool UpdateTimeStep(UEngine* InEngine) override;
	virtual ECustomTimeStepSynchronizationState GetSynchronizationState() const override;

private:
	void OnWorldCleanup(UWorld* World, bool bSessionEnded, bool bCleanupResources);

	FDelegateHandle WorldCleanupHandle;
	double RateHz = 30.0;
	int64 StepIndex = -1;
	int32 StepsToLog = 0;
	bool bInitialized = false;
	bool bManualStepping = false;

	/** Custom time step installed before this one, restored on Uninstall. */
	UPROPERTY(Transient)
	TObjectPtr<UEngineCustomTimeStep> PreviousTimeStep;
};
