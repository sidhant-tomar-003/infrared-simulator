#pragma once

#include "CoreMinimal.h"
#include "GameFramework/Actor.h"
#include "Engine/Scene.h" // ESceneCaptureSource
#include "InfraredSensorActor.generated.h"

class USceneCaptureComponent2D;
class UTextureRenderTarget2D;
class UMaterialInterface;
class UMaterialParameterCollection;

/**
 * Phase 1 IR sensor. A SceneCapture2D rendered at a configurable resolution, with an IR
 * post-process material and runtime parameters pushed to a Material Parameter Collection.
 * Resolution and zoom are parameters; no dimensions or distances are hardcoded.
 */
UCLASS()
class INFRAREDSENSOR_API AInfraredSensor : public AActor
{
	GENERATED_BODY()

public:
	AInfraredSensor();

	virtual void BeginPlay() override;
	virtual void Tick(float DeltaSeconds) override;

protected:
	/** Scene capture that renders the sensor view into the render target. */
	UPROPERTY(VisibleAnywhere, BlueprintReadOnly, Category = "IR Sensor")
	TObjectPtr<USceneCaptureComponent2D> CaptureComponent;

	/** Sensor native resolution. Drives the render target size; not hardcoded anywhere. */
	UPROPERTY(EditAnywhere, BlueprintReadWrite, Category = "IR Sensor|Capture")
	FIntPoint SensorResolution = FIntPoint(640, 480);

	/** Render target the capture writes to. Assign an asset to also show it in UI; if left empty, one is created at runtime. */
	UPROPERTY(EditAnywhere, BlueprintReadWrite, Category = "IR Sensor|Capture")
	TObjectPtr<UTextureRenderTarget2D> RenderTarget;

	/** IR post-process material (M_IRPostProcess) applied to the capture. */
	UPROPERTY(EditAnywhere, BlueprintReadWrite, Category = "IR Sensor|Capture")
	TObjectPtr<UMaterialInterface> PostProcessMaterial;

	/** Material Parameter Collection (MPC_IRSensor) the runtime parameters are written to. */
	UPROPERTY(EditAnywhere, BlueprintReadWrite, Category = "IR Sensor|Capture")
	TObjectPtr<UMaterialParameterCollection> ParameterCollection;

	/**
	 * Capture source. Final Color (LDR) runs the full post pipeline, so the IR post-process
	 * material is applied and the image is opaque for UI display. Scene color sources skip
	 * the material and write zero alpha, which reads as a black widget.
	 */
	UPROPERTY(EditAnywhere, BlueprintReadWrite, Category = "IR Sensor|Capture")
	TEnumAsByte<ESceneCaptureSource> CaptureSource = ESceneCaptureSource::SCS_FinalColorLDR;

	UPROPERTY(EditAnywhere, BlueprintReadWrite, Category = "IR Sensor|Capture")
	bool bCaptureEveryFrame = true;

	/** Field of view at zoom 1. Effective FOV = BaseFOV / Zoom. */
	UPROPERTY(EditAnywhere, BlueprintReadWrite, Category = "IR Sensor|Zoom", meta = (ClampMin = "1.0", ClampMax = "170.0"))
	float BaseFOV = 90.0f;

	UPROPERTY(EditAnywhere, BlueprintReadWrite, Category = "IR Sensor|Zoom", meta = (ClampMin = "0.1"))
	float Zoom = 1.0f;

	UPROPERTY(EditAnywhere, BlueprintReadWrite, Category = "IR Sensor|Zoom")
	float ZoomMin = 1.0f;

	UPROPERTY(EditAnywhere, BlueprintReadWrite, Category = "IR Sensor|Zoom")
	float ZoomMax = 10.0f;

	/** Temporal noise amplitude (placeholder NETD control for Phase 1). */
	UPROPERTY(EditAnywhere, BlueprintReadWrite, Category = "IR Sensor|Image", meta = (ClampMin = "0.0"))
	float NETD = 0.03f;

	/** 0 = white-hot, 1 = black-hot. */
	UPROPERTY(EditAnywhere, BlueprintReadWrite, Category = "IR Sensor|Image", meta = (ClampMin = "0", ClampMax = "1"))
	int32 PaletteIndex = 0;

	UPROPERTY(EditAnywhere, BlueprintReadWrite, Category = "IR Sensor|Image", meta = (ClampMin = "0.0"))
	float Gain = 1.0f;

	UPROPERTY(EditAnywhere, BlueprintReadWrite, Category = "IR Sensor|Image")
	float Level = 0.0f;

private:
	/** Seconds accumulated since BeginPlay, written to the MPC to drive temporal noise. */
	float TimeSeconds = 0.0f;

	void EnsureRenderTarget();
	void ApplyMaterialToCapture();
	void UpdateParameterCollection();
};
