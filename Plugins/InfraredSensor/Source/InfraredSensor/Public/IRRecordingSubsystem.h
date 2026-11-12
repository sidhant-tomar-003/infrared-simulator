#pragma once

#include "CoreMinimal.h"
#include "Subsystems/WorldSubsystem.h"
#include "IRRecordingSubsystem.generated.h"

class UIRDiskSink;

/**
 * Recording in a play world (docs/design.md section 6). Owns the disk sink of the running
 * session and ticks it. Live capture (FR-37): IR.Capture Start [Label] records every sensor in
 * the world to disk until IR.Capture Stop or the end of play. Under the realtime clock frames
 * may drop (counted in the manifest); with fixed-step time installed (IR.FixedStep) every
 * frame is written. The recorder (render mode) joins in Phase 5 checkpoint 3.
 */
UCLASS()
class INFRAREDSENSOR_API UIRRecordingSubsystem : public UTickableWorldSubsystem
{
	GENERATED_BODY()

public:
	/** Starts recording every sensor in this world. False when a session is running or no sensor can be recorded. */
	UFUNCTION(BlueprintCallable, Category = "IR Sensor|Recording")
	bool StartCapture(const FString& Label);

	/** Ends the running session, writing every frame still in flight. Returns the session folder, or empty when none was running. */
	UFUNCTION(BlueprintCallable, Category = "IR Sensor|Recording")
	FString StopCapture();

	UFUNCTION(BlueprintPure, Category = "IR Sensor|Recording")
	bool IsCapturing() const;

	/** The running session's sink; null when none is running. */
	UIRDiskSink* GetActiveSink() const
	{
		return ActiveSink;
	}

	// UTickableWorldSubsystem
	virtual void Tick(float DeltaTime) override;
	virtual TStatId GetStatId() const override;
	virtual void Deinitialize() override;

protected:
	/** Recording runs in play worlds (Play-in-Editor or a game), never in the editor world. */
	virtual bool DoesSupportWorldType(const EWorldType::Type WorldType) const override;

private:
	UPROPERTY(Transient)
	TObjectPtr<UIRDiskSink> ActiveSink;
};
