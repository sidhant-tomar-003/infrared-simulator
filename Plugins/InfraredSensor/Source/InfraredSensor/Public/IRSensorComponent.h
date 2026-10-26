#pragma once

#include "CoreMinimal.h"
#include "Components/SceneComponent.h"
#include "InfraredScenarioTypes.h" // EIRProviderMode
#include "IRSensorTypes.h"         // FIRSensorFrame
#include "ShowFlags.h"             // FEngineShowFlags
#include "IRSensorComponent.generated.h"

class AIRThermalEnvironment;
class IIRFrameSink;
class UMaterialInstanceDynamic;
class UMaterialInterface;
class USceneCaptureComponent2D;
class UTextureRenderTarget2D;

/**
 * Infrared sensor, attachable to any rig (docs/design.md sections 1 to 5). Looks along its +X
 * axis like a camera. At BeginPlay it creates its own scene capture and runs the two-stage
 * pipeline:
 *
 * - Stage 1 (signal): the capture renders the scene at detector resolution times the
 *   supersample factor, with M_IRSignal at the "Replacing the Tonemapper" location, into the
 *   signal target (temperature offset from ambient, class ID, range).
 * - Stage 2 (sensor): M_IRSensorStage, drawn at detector resolution, integrates each detector's
 *   block, adds deterministic temporal noise, and writes the radiometric target (kelvin) and the
 *   display target (palette applied).
 *
 * Both stages run only when the sensor's frame index advances (FrameRateHz on the simulation
 * clock); between frames the targets hold the last frame. World conditions (ambient, scenario
 * profile) come from the level's AIRThermalEnvironment and are shared by all sensors; every
 * property here is per sensor. After each frame the registered frame sinks are called.
 */
UCLASS(ClassGroup = (InfraredSensor), meta = (BlueprintSpawnableComponent, DisplayName = "IR Sensor"))
class INFRAREDSENSOR_API UIRSensorComponent : public USceneComponent
{
	GENERATED_BODY()

public:
	UIRSensorComponent();

	virtual void BeginPlay() override;
	virtual void EndPlay(const EEndPlayReason::Type EndPlayReason) override;
	virtual void TickComponent(float DeltaTime, ELevelTick TickType, FActorComponentTickFunction* ThisTickFunction) override;

	/** Detector size limits per axis (docs/design.md section 7.1). */
	static constexpr int32 MinDetectorSize = 16;
	static constexpr int32 MaxDetectorSize = 4096;

	/** Supersample factor limits. */
	static constexpr int32 MinSupersampleFactor = 1;
	static constexpr int32 MaxSupersampleFactor = 4;

	/** Sensor frame rate limits in Hz. */
	static constexpr float MinFrameRateHz = 1.0f;
	static constexpr float MaxFrameRateHz = 60.0f;

	/** Largest noise seed; the shader receives it as a float, exact below 2^24. */
	static constexpr int32 MaxNoiseSeed = (1 << 24) - 1;

	/** Sets the detector resolution, clamped per axis to [MinDetectorSize, MaxDetectorSize]. Applies on the next sensor frame. */
	UFUNCTION(BlueprintCallable, Category = "IR Sensor|Capture")
	void SetSensorResolution(FIntPoint NewResolution);

	UFUNCTION(BlueprintPure, Category = "IR Sensor|Capture")
	FIntPoint GetSensorResolution() const
	{
		return SensorResolution;
	}

	/** Switches between the trimmed and the untrimmed capture configuration. */
	UFUNCTION(BlueprintCallable, Category = "IR Sensor|Capture")
	void SetTrimCapture(bool bTrim);

	UFUNCTION(BlueprintPure, Category = "IR Sensor|Capture")
	bool IsCaptureTrimmed() const
	{
		return bTrimCapture;
	}

	/**
	 * Renders a sensor frame on every engine tick, ignoring FrameRateHz. For the benchmark only,
	 * so every measured frame includes the capture (docs/design.md section 10.3); the frame
	 * index, and so the noise, still follows the clock.
	 */
	void SetRenderEveryTick(bool bEnable)
	{
		bRenderEveryTick = bEnable;
	}

	bool IsRenderingEveryTick() const
	{
		return bRenderEveryTick;
	}

	/** Display output: palette applied, detector resolution. Null before BeginPlay. */
	UFUNCTION(BlueprintPure, Category = "IR Sensor|Output")
	UTextureRenderTarget2D* GetDisplayTarget() const
	{
		return DisplayTarget;
	}

	/** Radiometric output: R apparent temperature with noise (K), G class ID, B range (m), detector resolution. */
	UFUNCTION(BlueprintPure, Category = "IR Sensor|Output")
	UTextureRenderTarget2D* GetRadiometricTarget() const
	{
		return RadiometricTarget;
	}

	/** Stage 1 output: R temperature offset from ambient (K), G class ID, B range (m), render resolution. */
	UFUNCTION(BlueprintPure, Category = "IR Sensor|Output")
	UTextureRenderTarget2D* GetSignalTarget() const
	{
		return SignalTarget;
	}

	/** Registers a frame sink; it is called after every sensor frame until removed or destroyed. */
	void AddFrameSink(TScriptInterface<IIRFrameSink> Sink);
	void RemoveFrameSink(TScriptInterface<IIRFrameSink> Sink);

protected:
	/** Detector resolution. Drives the radiometric and display targets; not built in anywhere. */
	UPROPERTY(EditAnywhere, BlueprintReadWrite, Category = "IR Sensor|Capture")
	FIntPoint SensorResolution = FIntPoint(640, 512);

	/**
	 * Supersample factor k: the scene renders at k times the detector resolution and each detector
	 * averages its k x k block (docs/design.md section 4.1). 1 is the Preview fidelity.
	 */
	UPROPERTY(EditAnywhere, BlueprintReadWrite, Category = "IR Sensor|Capture", meta = (ClampMin = "1", ClampMax = "4"))
	int32 SupersampleFactor = 1;

	/** Sensor frame rate. The image updates at this rate whatever the render rate (docs/design.md section 5.1). */
	UPROPERTY(EditAnywhere, BlueprintReadWrite, Category = "IR Sensor|Capture", meta = (ClampMin = "1.0", ClampMax = "60.0"))
	float FrameRateHz = 30.0f;

	/** Stage 1 material (M_IRSignal): Post Process domain, "Replacing the Tonemapper" location. Read at BeginPlay. */
	UPROPERTY(EditAnywhere, BlueprintReadWrite, Category = "IR Sensor|Capture")
	TObjectPtr<UMaterialInterface> SignalMaterial;

	/** Stage 2 material (M_IRSensorStage): Surface domain, Unlit, drawn into the sensor's targets. Read at BeginPlay. */
	UPROPERTY(EditAnywhere, BlueprintReadWrite, Category = "IR Sensor|Capture")
	TObjectPtr<UMaterialInterface> SensorStageMaterial;

	/**
	 * Trimmed capture (docs/design.md section 2.2): the capture skips everything the thermal
	 * signal does not use (lighting, shadows, Lumen, reflections, ambient occlusion, fog, sky,
	 * bloom, and lens effects) and uses fixed exposure. Off restores the engine's default
	 * capture, for cost comparison in the benchmark.
	 */
	UPROPERTY(EditAnywhere, BlueprintReadWrite, Category = "IR Sensor|Capture")
	bool bTrimCapture = true;

	/** Field of view at zoom 1. Effective FOV = BaseFOV / Zoom. */
	UPROPERTY(EditAnywhere, BlueprintReadWrite, Category = "IR Sensor|Zoom", meta = (ClampMin = "1.0", ClampMax = "170.0"))
	float BaseFOV = 90.0f;

	UPROPERTY(EditAnywhere, BlueprintReadWrite, Category = "IR Sensor|Zoom", meta = (ClampMin = "0.1"))
	float Zoom = 1.0f;

	UPROPERTY(EditAnywhere, BlueprintReadWrite, Category = "IR Sensor|Zoom")
	float ZoomMin = 1.0f;

	UPROPERTY(EditAnywhere, BlueprintReadWrite, Category = "IR Sensor|Zoom")
	float ZoomMax = 10.0f;

	/** Temporal noise: standard deviation in kelvin (noise-equivalent temperature difference). */
	UPROPERTY(EditAnywhere, BlueprintReadWrite, Category = "IR Sensor|Image", meta = (ClampMin = "0.0", ClampMax = "1.0"))
	float NETD = 0.05f;

	/** Seed of this sensor's noise. The same seed and frame index always give the same noise. */
	UPROPERTY(EditAnywhere, BlueprintReadWrite, Category = "IR Sensor|Image", meta = (ClampMin = "0", ClampMax = "16777215"))
	int32 NoiseSeed = 0;

	/** 0 = white-hot, 1 = black-hot. */
	UPROPERTY(EditAnywhere, BlueprintReadWrite, Category = "IR Sensor|Image", meta = (ClampMin = "0", ClampMax = "1"))
	int32 PaletteIndex = 0;

	UPROPERTY(EditAnywhere, BlueprintReadWrite, Category = "IR Sensor|Image", meta = (ClampMin = "0.0"))
	float Gain = 1.0f;

	UPROPERTY(EditAnywhere, BlueprintReadWrite, Category = "IR Sensor|Image")
	float Level = 0.0f;

	/**
	 * Interim display span in kelvin: ambient reads mid-grey and +/- ThermalSpan/2 fills the
	 * range. Provisional stand-in for the radiance mapping and gain control (docs/design.md
	 * section 4.6).
	 */
	UPROPERTY(EditAnywhere, BlueprintReadWrite, Category = "IR Sensor|Image", meta = (ClampMin = "0.01"))
	float ThermalSpan = 60.0f;

	/** Which temperature provider produces the signal. Material and zero-touch fall back to luminance until Phase 6. */
	UPROPERTY(EditAnywhere, BlueprintReadWrite, Category = "IR Sensor|Provider")
	EIRProviderMode ProviderMode = EIRProviderMode::Stencil;

private:
	/** Scene capture created at BeginPlay and attached to this component. */
	UPROPERTY(Transient)
	TObjectPtr<USceneCaptureComponent2D> Capture;

	/** Stage 1 output at render resolution (RGBA 16-bit float). */
	UPROPERTY(Transient)
	TObjectPtr<UTextureRenderTarget2D> SignalTarget;

	/** Stage 2 radiometric output at detector resolution (RGBA 32-bit float). */
	UPROPERTY(Transient)
	TObjectPtr<UTextureRenderTarget2D> RadiometricTarget;

	/** Stage 2 display output at detector resolution (RGBA 16-bit float). */
	UPROPERTY(Transient)
	TObjectPtr<UTextureRenderTarget2D> DisplayTarget;

	/** Dynamic instance of the stage 1 material, so the class lookup texture binds at runtime. */
	UPROPERTY(Transient)
	TObjectPtr<UMaterialInstanceDynamic> SignalMID;

	/**
	 * Two dynamic instances of the stage 2 material, one per output (OutputMode 0 radiometric,
	 * 1 display), so both draws in one frame never depend on a parameter change between them.
	 */
	UPROPERTY(Transient)
	TObjectPtr<UMaterialInstanceDynamic> RadiometricMID;

	UPROPERTY(Transient)
	TObjectPtr<UMaterialInstanceDynamic> DisplayMID;

	/** Frame sinks, called after each frame. Weak, so a destroyed sink drops out. */
	TArray<TWeakObjectPtr<UObject>> FrameSinks;

	/** Environment found at BeginPlay or later; re-looked-up while missing. */
	TWeakObjectPtr<AIRThermalEnvironment> Environment;

	/** Whether the missing-environment warning was logged, so it is logged once. */
	bool bWarnedNoEnvironment = false;

	/** Benchmark override, see SetRenderEveryTick. */
	bool bRenderEveryTick = false;

	/** Last frame index rendered; -1 before the first frame. */
	int64 LastFrameIndex = -1;

	/** Show flags as the capture created them, restored before each reconfiguration. */
	TOptional<FEngineShowFlags> UntrimmedShowFlags;

	/** Trim state last applied to the capture, so a change is applied once. */
	TOptional<bool> AppliedTrim;

	FIntPoint GetClampedDetector() const;
	int32 GetClampedSupersampleFactor() const;
	float GetClampedFrameRateHz() const;

	void CreateCapture();
	void EnsureTargets();
	void ApplyCaptureConfiguration();
	void CreateMaterialInstances();
	AIRThermalEnvironment* ResolveEnvironment();
	void UpdateMaterialInstances(int64 FrameIndex);
	void RenderSensorFrame(int64 FrameIndex);
	void NotifyFrameSinks(int64 FrameIndex);
};
