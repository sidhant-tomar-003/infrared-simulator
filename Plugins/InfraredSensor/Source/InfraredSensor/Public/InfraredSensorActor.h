#pragma once

#include "CoreMinimal.h"
#include "GameFramework/Actor.h"
#include "Engine/Scene.h"          // ESceneCaptureSource
#include "InfraredScenarioTypes.h" // EIRProviderMode, FIRScenarioClassRow
#include "InfraredSensorActor.generated.h"

class USceneCaptureComponent2D;
class UTextureRenderTarget2D;
class UMaterialInterface;
class UMaterialInstanceDynamic;
class UMaterialParameterCollection;
class UDataTable;
class UTexture2D;

/**
 * IR sensor actor. A SceneCapture2D rendered at a configurable resolution, with an IR
 * post-process material and runtime parameters pushed to a Material Parameter Collection.
 * Resolution and zoom are parameters; no dimensions or distances are hardcoded.
 *
 * Phase 2 adds the stencil-class provider: a scenario profile (a DataTable of
 * FIRScenarioClassRow) is packed into a per-class lookup texture and bound to a dynamic
 * instance of the post-process material, which maps Custom Stencil to apparent temperature.
 * See docs/design.md section 3.5.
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
     * material is applied and the image is opaque for UI display. Scene color sources skip the
     * material and write zero alpha, which reads as a black widget.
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

	/** Which temperature provider feeds the filter. Written to the MPC as ProviderMode (0/1/2). */
	UPROPERTY(EditAnywhere, BlueprintReadWrite, Category = "IR Sensor|Provider")
	EIRProviderMode ProviderMode = EIRProviderMode::Stencil;

	/** Scenario profile: a DataTable of FIRScenarioClassRow feeding the stencil-class lookup. */
	UPROPERTY(EditAnywhere, BlueprintReadWrite, Category = "IR Sensor|Provider")
	TObjectPtr<UDataTable> ScenarioProfile;

	/** Ambient temperature baseline, in degrees. Class temperatures are expressed relative to it. */
	UPROPERTY(EditAnywhere, BlueprintReadWrite, Category = "IR Sensor|Provider")
	float AmbientTemp = 15.0f;

	/**
     * Interim display span in degrees mapped across the output range in stencil mode: ambient
     * reads mid-gray and +/- ThermalSpan/2 fills the range. Provisional stand-in for the Phase 3
     * Stefan-Boltzmann radiance mapping and AGC (docs/design.md section 3.5).
     */
	UPROPERTY(EditAnywhere, BlueprintReadWrite, Category = "IR Sensor|Provider", meta = (ClampMin = "0.01"))
	float ThermalSpan = 60.0f;

private:
	/** Seconds accumulated since BeginPlay, written to the MPC to drive temporal noise. */
	float TimeSeconds = 0.0f;

	/** Dynamic instance of the post-process material, so the class lookup texture binds at runtime. */
	UPROPERTY(Transient)
	TObjectPtr<UMaterialInstanceDynamic> PostProcessMID;

	/** Runtime per-class lookup texture built from ScenarioProfile. Not a committed asset. */
	UPROPERTY(Transient)
	TObjectPtr<UTexture2D> ClassLUTTexture;

	/** Profile the current lookup texture was built from, so it rebuilds only when the profile changes. */
	UPROPERTY(Transient)
	TObjectPtr<UDataTable> BuiltProfile;

	/** Number of classes in the current lookup texture (its width), written to the material instance. */
	int32 CachedNumClasses = 0;

	void EnsureRenderTarget();
	void ApplyMaterialToCapture();
	void UpdateParameterCollection();
	void RebuildClassLUT();
	void UpdateMaterialInstance();
};
