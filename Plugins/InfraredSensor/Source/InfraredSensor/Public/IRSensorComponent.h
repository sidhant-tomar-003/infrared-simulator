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
#if WITH_EDITOR
	virtual void PostEditChangeProperty(FPropertyChangedEvent& PropertyChangedEvent) override;
#endif

	// Parameter ranges (docs/design.md section 7.1). Setters clamp to them; the ClampMin and
	// ClampMax metadata on the properties repeats them for the editor.
	static constexpr int32 MinDetectorSize = 16;
	static constexpr int32 MaxDetectorSize = 4096;
	static constexpr int32 MinSupersampleFactor = 1;
	static constexpr int32 MaxSupersampleFactor = 4;
	static constexpr float MinFrameRateHz = 1.0f;
	static constexpr float MaxFrameRateHz = 60.0f;
	static constexpr float MinBaseFOV = 1.0f;
	static constexpr float MaxBaseFOV = 170.0f;
	static constexpr float MinZoom = 0.1f;
	static constexpr float MaxZoom = 100.0f;
	static constexpr float MaxNETD = 1.0f;
	static constexpr int32 MaxNoiseSeed = (1 << 24) - 1; // the shader receives it as a float, exact below 2^24
	static constexpr float MaxGain = 100.0f;
	static constexpr float MinLevel = -1.0f;
	static constexpr float MaxLevel = 1.0f;
	static constexpr float MinThermalSpan = 0.01f;
	static constexpr float MaxThermalSpan = 1000.0f;

	/** Raised after any setter changes a parameter, for user interfaces (FR-27). */
	DECLARE_DYNAMIC_MULTICAST_DELEGATE_OneParam(FOnIRSensorSettingsChanged, UIRSensorComponent*, Sensor);

	UPROPERTY(BlueprintAssignable, Category = "IR Sensor")
	FOnIRSensorSettingsChanged OnSettingsChanged;

	// Runtime control API (docs/design.md section 7.2, FR-26, FR-27). Every setter clamps to the
	// documented range, ignores non-finite input, applies on the next sensor frame, and raises
	// OnSettingsChanged when the value changes.

	/**
	 * Applies a sensor preset row (docs/design.md section 9.1): detector resolution, frame rate,
	 * NETD, and horizontal field of view (as BaseFOV; zoom is kept). Returns false, and changes
	 * nothing, when the table or the row is missing.
	 */
	UFUNCTION(BlueprintCallable, Category = "IR Sensor|Presets")
	bool ApplySensorPreset(FName PresetName);

	UFUNCTION(BlueprintPure, Category = "IR Sensor|Presets")
	FName GetSensorPreset() const
	{
		return SensorPreset;
	}

	/** Sets the supersample factor from a fidelity preset (docs/design.md section 9.2). Custom is ignored. */
	UFUNCTION(BlueprintCallable, Category = "IR Sensor|Presets")
	void SetFidelity(EIRFidelity NewFidelity);

	/** Fidelity preset matching the current supersample factor, or Custom. */
	UFUNCTION(BlueprintPure, Category = "IR Sensor|Presets")
	EIRFidelity GetFidelity() const;

	UFUNCTION(BlueprintCallable, Category = "IR Sensor|Capture")
	void SetSensorResolution(FIntPoint NewResolution);

	UFUNCTION(BlueprintPure, Category = "IR Sensor|Capture")
	FIntPoint GetSensorResolution() const
	{
		return SensorResolution;
	}

	UFUNCTION(BlueprintCallable, Category = "IR Sensor|Capture")
	void SetSupersampleFactor(int32 NewFactor);

	UFUNCTION(BlueprintPure, Category = "IR Sensor|Capture")
	int32 GetSupersampleFactor() const
	{
		return SupersampleFactor;
	}

	/** Supersample factor actually rendered: the requested one, lowered by the render-pixel cap when needed. */
	UFUNCTION(BlueprintPure, Category = "IR Sensor|Capture")
	int32 GetEffectiveSupersampleFactor() const;

	UFUNCTION(BlueprintCallable, Category = "IR Sensor|Capture")
	void SetFrameRateHz(float NewRateHz);

	UFUNCTION(BlueprintPure, Category = "IR Sensor|Capture")
	float GetFrameRateHz() const
	{
		return FrameRateHz;
	}

	/** Switches between the trimmed and the untrimmed capture configuration. */
	UFUNCTION(BlueprintCallable, Category = "IR Sensor|Capture")
	void SetTrimCapture(bool bTrim);

	UFUNCTION(BlueprintPure, Category = "IR Sensor|Capture")
	bool IsCaptureTrimmed() const
	{
		return bTrimCapture;
	}

	UFUNCTION(BlueprintCallable, Category = "IR Sensor|Zoom")
	void SetBaseFOV(float NewBaseFOV);

	UFUNCTION(BlueprintPure, Category = "IR Sensor|Zoom")
	float GetBaseFOV() const
	{
		return BaseFOV;
	}

	/** Sets the zoom, clamped to [ZoomMin, ZoomMax]. */
	UFUNCTION(BlueprintCallable, Category = "IR Sensor|Zoom")
	void SetZoom(float NewZoom);

	UFUNCTION(BlueprintPure, Category = "IR Sensor|Zoom")
	float GetZoom() const
	{
		return Zoom;
	}

	/** Sets the zoom limits (each clamped to [MinZoom, MaxZoom], minimum not above maximum) and re-clamps the zoom. */
	UFUNCTION(BlueprintCallable, Category = "IR Sensor|Zoom")
	void SetZoomLimits(float NewZoomMin, float NewZoomMax);

	/** Effective horizontal field of view in degrees: BaseFOV / Zoom. */
	UFUNCTION(BlueprintPure, Category = "IR Sensor|Zoom")
	float GetEffectiveFOV() const;

	UFUNCTION(BlueprintCallable, Category = "IR Sensor|Image")
	void SetNETD(float NewNETD);

	UFUNCTION(BlueprintPure, Category = "IR Sensor|Image")
	float GetNETD() const
	{
		return NETD;
	}

	UFUNCTION(BlueprintCallable, Category = "IR Sensor|Image")
	void SetNoiseSeed(int32 NewSeed);

	UFUNCTION(BlueprintPure, Category = "IR Sensor|Image")
	int32 GetNoiseSeed() const
	{
		return NoiseSeed;
	}

	UFUNCTION(BlueprintCallable, Category = "IR Sensor|Image")
	void SetPalette(EIRPalette NewPalette);

	UFUNCTION(BlueprintPure, Category = "IR Sensor|Image")
	EIRPalette GetPalette() const
	{
		return Palette;
	}

	UFUNCTION(BlueprintCallable, Category = "IR Sensor|Image")
	void SetGain(float NewGain);

	UFUNCTION(BlueprintPure, Category = "IR Sensor|Image")
	float GetGain() const
	{
		return Gain;
	}

	UFUNCTION(BlueprintCallable, Category = "IR Sensor|Image")
	void SetLevel(float NewLevel);

	UFUNCTION(BlueprintPure, Category = "IR Sensor|Image")
	float GetLevel() const
	{
		return Level;
	}

	UFUNCTION(BlueprintCallable, Category = "IR Sensor|Image")
	void SetThermalSpan(float NewSpan);

	UFUNCTION(BlueprintPure, Category = "IR Sensor|Image")
	float GetThermalSpan() const
	{
		return ThermalSpan;
	}

	UFUNCTION(BlueprintCallable, Category = "IR Sensor|Provider")
	void SetProviderMode(EIRProviderMode NewMode);

	UFUNCTION(BlueprintPure, Category = "IR Sensor|Provider")
	EIRProviderMode GetProviderMode() const
	{
		return ProviderMode;
	}

	/** Names of the rows in the sensor preset table, for the editor drop-down and user interfaces. */
	UFUNCTION(BlueprintPure, Category = "IR Sensor|Presets")
	TArray<FName> GetSensorPresetNames() const;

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

	/**
	 * Renders one sensor frame now for FrameIndex, which seeds the noise, whatever the simulation
	 * clock says (docs/design.md section 5.1). Used by the functional tests now and by the
	 * recorder in Phase 5. The frame is queued on the render thread like a clock-driven one;
	 * reading a target back waits for it. Does not change which frame the clock-driven tick
	 * renders next. Returns false, and renders nothing, before BeginPlay or without a signal
	 * material.
	 */
	bool RenderFrameNow(int64 FrameIndex);

	/**
	 * Forgets the last frame index rendered, so the next clock-driven tick renders whatever its
	 * frame index. The recorder calls it when simulation time restarts at 0, so the recording's
	 * frame 0 renders even when the sensor last rendered a frame 0 during warm-up.
	 */
	void ResetFrameCadence()
	{
		LastFrameIndex = -1;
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

	/** The sensor's current parameters, as a frame rendered now would record them (FR-35). */
	FIRSensorSnapshot MakeSnapshot() const;

	/** Registers a frame sink; it is called after every sensor frame until removed or destroyed. */
	void AddFrameSink(TScriptInterface<IIRFrameSink> Sink);
	void RemoveFrameSink(TScriptInterface<IIRFrameSink> Sink);

protected:
	// Properties are edited in the details panel, keyed in Sequencer (Interp), and set from
	// Blueprint through the setters above (BlueprintSetter). Defaults equal the default sensor
	// preset, BosonPlus640_50, at Preview fidelity; a test checks this against the CSV.

	/**
	 * Sensor preset last applied (a row of the preset table). Choosing one in the editor fills
	 * in the preset's values; the individual properties stay editable afterwards.
	 */
	UPROPERTY(EditAnywhere, BlueprintReadOnly, Category = "IR Sensor|Presets", meta = (GetOptions = "GetSensorPresetNames"))
	FName SensorPreset = TEXT("BosonPlus640_50");

	/** Detector resolution. Drives the radiometric and display targets; not built in anywhere. */
	UPROPERTY(EditAnywhere, BlueprintReadWrite, BlueprintSetter = SetSensorResolution, Category = "IR Sensor|Capture", meta = (ClampMin = "16", ClampMax = "4096"))
	FIntPoint SensorResolution = FIntPoint(640, 512);

	/**
	 * Supersample factor k: the scene renders at k times the detector resolution and each detector
	 * averages its k x k block (docs/design.md section 4.1). Lowered at render time when the
	 * render-pixel cap requires it (GetEffectiveSupersampleFactor).
	 */
	UPROPERTY(EditAnywhere, BlueprintReadWrite, BlueprintSetter = SetSupersampleFactor, Interp, Category = "IR Sensor|Capture", meta = (ClampMin = "1", ClampMax = "4"))
	int32 SupersampleFactor = 1;

	/** Sensor frame rate. The image updates at this rate whatever the render rate (docs/design.md section 5.1). */
	UPROPERTY(EditAnywhere, BlueprintReadWrite, BlueprintSetter = SetFrameRateHz, Interp, Category = "IR Sensor|Capture", meta = (ClampMin = "1.0", ClampMax = "60.0"))
	float FrameRateHz = 30.0f;

	/** Stage 1 material (M_IRSignal): Post Process domain, "Replacing the Tonemapper" location. Read at BeginPlay. */
	UPROPERTY(EditAnywhere, BlueprintReadOnly, Category = "IR Sensor|Capture")
	TObjectPtr<UMaterialInterface> SignalMaterial;

	/** Stage 2 material (M_IRSensorStage): Surface domain, Unlit, drawn into the sensor's targets. Read at BeginPlay. */
	UPROPERTY(EditAnywhere, BlueprintReadOnly, Category = "IR Sensor|Capture")
	TObjectPtr<UMaterialInterface> SensorStageMaterial;

	/**
	 * Trimmed capture (docs/design.md section 2.2): the capture skips everything the thermal
	 * signal does not use (lighting, shadows, Lumen, reflections, ambient occlusion, fog, sky,
	 * bloom, and lens effects) and uses fixed exposure. Off restores the engine's default
	 * capture, for cost comparison in the benchmark.
	 */
	UPROPERTY(EditAnywhere, BlueprintReadWrite, BlueprintSetter = SetTrimCapture, Category = "IR Sensor|Capture")
	bool bTrimCapture = true;

	/** Horizontal field of view at zoom 1, in degrees. Effective FOV = BaseFOV / Zoom. */
	UPROPERTY(EditAnywhere, BlueprintReadWrite, BlueprintSetter = SetBaseFOV, Interp, Category = "IR Sensor|Zoom", meta = (ClampMin = "1.0", ClampMax = "170.0"))
	float BaseFOV = 50.0f;

	UPROPERTY(EditAnywhere, BlueprintReadWrite, BlueprintSetter = SetZoom, Interp, Category = "IR Sensor|Zoom", meta = (ClampMin = "0.1", ClampMax = "100.0"))
	float Zoom = 1.0f;

	/** Zoom limits; set both with SetZoomLimits. */
	UPROPERTY(EditAnywhere, BlueprintReadOnly, Category = "IR Sensor|Zoom", meta = (ClampMin = "0.1", ClampMax = "100.0"))
	float ZoomMin = 1.0f;

	UPROPERTY(EditAnywhere, BlueprintReadOnly, Category = "IR Sensor|Zoom", meta = (ClampMin = "0.1", ClampMax = "100.0"))
	float ZoomMax = 10.0f;

	/** Temporal noise: standard deviation in kelvin (noise-equivalent temperature difference). */
	UPROPERTY(EditAnywhere, BlueprintReadWrite, BlueprintSetter = SetNETD, Interp, Category = "IR Sensor|Image", meta = (ClampMin = "0.0", ClampMax = "1.0"))
	float NETD = 0.03f;

	/** Seed of this sensor's noise. The same seed and frame index always give the same noise. */
	UPROPERTY(EditAnywhere, BlueprintReadWrite, BlueprintSetter = SetNoiseSeed, Category = "IR Sensor|Image", meta = (ClampMin = "0", ClampMax = "16777215"))
	int32 NoiseSeed = 0;

	UPROPERTY(EditAnywhere, BlueprintReadWrite, BlueprintSetter = SetPalette, Interp, Category = "IR Sensor|Image")
	EIRPalette Palette = EIRPalette::WhiteHot;

	UPROPERTY(EditAnywhere, BlueprintReadWrite, BlueprintSetter = SetGain, Interp, Category = "IR Sensor|Image", meta = (ClampMin = "0.0", ClampMax = "100.0"))
	float Gain = 1.0f;

	UPROPERTY(EditAnywhere, BlueprintReadWrite, BlueprintSetter = SetLevel, Interp, Category = "IR Sensor|Image", meta = (ClampMin = "-1.0", ClampMax = "1.0"))
	float Level = 0.0f;

	/**
	 * Interim display span in kelvin: ambient reads mid-grey and +/- ThermalSpan/2 fills the
	 * range. Provisional stand-in for the radiance mapping and gain control (docs/design.md
	 * section 4.6).
	 */
	UPROPERTY(EditAnywhere, BlueprintReadWrite, BlueprintSetter = SetThermalSpan, Interp, Category = "IR Sensor|Image", meta = (ClampMin = "0.01", ClampMax = "1000.0"))
	float ThermalSpan = 60.0f;

	/** Which temperature provider produces the signal. Material and zero-touch fall back to luminance until Phase 6. */
	UPROPERTY(EditAnywhere, BlueprintReadWrite, BlueprintSetter = SetProviderMode, Category = "IR Sensor|Provider")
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

	/** Requested factor whose cap reduction was last logged, so a reduction is logged once. */
	int32 LoggedCappedFactor = 0;

	/** Last frame index rendered; -1 before the first frame. */
	int64 LastFrameIndex = -1;

	/** Show flags as the capture created them, restored before each reconfiguration. */
	TOptional<FEngineShowFlags> UntrimmedShowFlags;

	/** Trim state last applied to the capture, so a change is applied once. */
	TOptional<bool> AppliedTrim;

	FIntPoint GetClampedDetector() const;
	float GetClampedFrameRateHz() const;

	/** Applies a preset row's values without raising OnSettingsChanged. Returns false when the row is missing. */
	bool ApplySensorPresetRow(FName PresetName);
	void NotifySettingsChanged();

	void CreateCapture();
	void EnsureTargets();

	/** Brings the targets, field of view, and capture configuration up to date before a frame. */
	void PrepareCapture();
	void ApplyCaptureConfiguration();
	void CreateMaterialInstances();
	AIRThermalEnvironment* ResolveEnvironment();
	void UpdateMaterialInstances(int64 FrameIndex);
	void RenderSensorFrame(int64 FrameIndex);
	void NotifyFrameSinks(int64 FrameIndex);
};
