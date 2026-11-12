#include "IRSensorComponent.h"
#include "InfraredSensorMath.h"
#include "InfraredSensorModule.h"
#include "IRContent.h"
#include "IRFrameSink.h"
#include "IRMath.h"
#include "IRSensorSettings.h"
#include "IRSimClockSubsystem.h"
#include "IRThermalEnvironment.h"

#include "Components/SceneCaptureComponent2D.h"
#include "Engine/DataTable.h"
#include "Engine/Texture2D.h"
#include "Engine/TextureRenderTarget2D.h"
#include "Engine/World.h"
#include "Kismet/KismetRenderingLibrary.h"
#include "MaterialTypes.h" // FHashedMaterialParameterInfo
#include "Materials/MaterialInstanceDynamic.h"
#include "Materials/MaterialInterface.h"
#include "UObject/ConstructorHelpers.h"

#include <limits>

namespace
{
/**
     * Show flags the trimmed capture turns off (docs/design.md section 2.2). The stencil signal
     * needs only depth, the base pass, custom depth and stencil, emissive, and post-processing,
     * so lighting and everything built on it are skipped. Names are looked up at runtime; a name
     * this engine version does not have is logged and skipped.
     */
const TCHAR* const TrimmedShowFlagNames[] = {
	TEXT("Lighting"),
	TEXT("DynamicShadows"),
	TEXT("ContactShadows"),
	TEXT("GlobalIllumination"),
	TEXT("LumenGlobalIllumination"),
	TEXT("LumenReflections"),
	TEXT("ReflectionEnvironment"),
	TEXT("ScreenSpaceReflections"),
	TEXT("AmbientOcclusion"),
	TEXT("DistanceFieldAO"),
	TEXT("SkyLighting"),
	TEXT("Fog"),
	TEXT("VolumetricFog"),
	TEXT("Atmosphere"),
	TEXT("Cloud"),
	TEXT("Bloom"),
	TEXT("MotionBlur"),
	TEXT("DepthOfField"),
	TEXT("EyeAdaptation"),
	TEXT("LensFlares"),
	TEXT("Vignette"),
	TEXT("Grain"),
	TEXT("SceneColorFringe"),
};

/** Mask for values the shaders receive as floats, which are exact below 2^24. */
constexpr uint32 FloatExactMask = (1u << 24) - 1u;

/**
 * Logs every expected parameter the material instance does not expose. Setting a parameter
 * that does not exist is silently ignored by the engine, so a misnamed parameter node would
 * otherwise show up only as a wrong image (docs/asset-reference.md section 2).
 */
void ValidateParameters(const UMaterialInstanceDynamic* Instance, TConstArrayView<const TCHAR*> Scalars, TConstArrayView<const TCHAR*> Textures, const FString& Owner)
{
	if (!Instance)
	{
		return;
	}
	for (const TCHAR* Name : Scalars)
	{
		float Value = 0.0f;
		if (!Instance->GetScalarParameterValue(FHashedMaterialParameterInfo(FName(Name)), Value))
		{
			UE_LOG(LogInfraredSensor, Warning, TEXT("%s: material %s has no scalar parameter '%s'."), *Owner, *GetNameSafe(Instance->Parent), Name);
		}
	}
	for (const TCHAR* Name : Textures)
	{
		UTexture* Value = nullptr;
		if (!Instance->GetTextureParameterValue(FHashedMaterialParameterInfo(FName(Name)), Value))
		{
			UE_LOG(LogInfraredSensor, Warning, TEXT("%s: material %s has no texture parameter '%s'."), *Owner, *GetNameSafe(Instance->Parent), Name);
		}
	}
}

/**
 * Returns a render target of the given size, format, and filter, creating or resizing as
 * needed. Created like UKismetRenderingLibrary::CreateRenderTarget2D, but with the filter set
 * before the resource exists, because changing it later recreates the resource.
 */
UTextureRenderTarget2D* EnsureTarget(UObject* Outer, UTextureRenderTarget2D* Existing, const FIntPoint& Size, ETextureRenderTargetFormat Format, TextureFilter Filter)
{
	if (!Existing)
	{
		UTextureRenderTarget2D* Target = NewObject<UTextureRenderTarget2D>(Outer);
		Target->RenderTargetFormat = Format;
		Target->ClearColor = FLinearColor::Black;
		Target->bAutoGenerateMips = false;
		Target->Filter = Filter;
		Target->AddressX = TA_Clamp; // render targets wrap by default; a bilinear read at an
		Target->AddressY = TA_Clamp; // edge would then blend with the opposite edge
		Target->InitAutoFormat(Size.X, Size.Y);
		Target->UpdateResourceImmediate(true);
		return Target;
	}
	if (Existing->SizeX != Size.X || Existing->SizeY != Size.Y)
	{
		Existing->ResizeTarget(Size.X, Size.Y);
	}
	return Existing;
}
} // namespace

UIRSensorComponent::UIRSensorComponent()
{
	PrimaryComponentTick.bCanEverTick = true;

	// After movement, physics, and animation, so the capture uses this frame's final pose, and
	// after the environment (TG_PrePhysics) has written this frame's world parameters.
	PrimaryComponentTick.TickGroup = TG_PostUpdateWork;

	// Plugin defaults, so a newly placed sensor works without setup.
	static ConstructorHelpers::FObjectFinder<UMaterialInterface> DefaultSignal(FIRAssetPaths::SignalMaterial);
	static ConstructorHelpers::FObjectFinder<UMaterialInterface> DefaultSensorStage(FIRAssetPaths::SensorStageMaterial);
	SignalMaterial = DefaultSignal.Object;
	SensorStageMaterial = DefaultSensorStage.Object;
}

void UIRSensorComponent::BeginPlay()
{
	Super::BeginPlay();

	CreateCapture();
	EnsureTargets();
	ApplyCaptureConfiguration();
	CreateMaterialInstances();
	ResolveEnvironment();
	LastFrameIndex = -1;
}

void UIRSensorComponent::EndPlay(const EEndPlayReason::Type EndPlayReason)
{
	if (Capture)
	{
		Capture->DestroyComponent();
		Capture = nullptr;
	}
	FrameSinks.Reset();

	Super::EndPlay(EndPlayReason);
}

void UIRSensorComponent::TickComponent(float DeltaTime, ELevelTick TickType, FActorComponentTickFunction* ThisTickFunction)
{
	Super::TickComponent(DeltaTime, TickType, ThisTickFunction);

	if (!Capture)
	{
		return;
	}

	PrepareCapture();

	// Render only when this sensor's frame index advances; otherwise hold the last frame.
	const UIRSimClockSubsystem* Clock = GetWorld() ? GetWorld()->GetSubsystem<UIRSimClockSubsystem>() : nullptr;
	const int64 FrameIndex = Clock ? Clock->GetFrameIndex(GetClampedFrameRateHz()) : LastFrameIndex + 1;
	if (FrameIndex != LastFrameIndex || bRenderEveryTick)
	{
		RenderSensorFrame(FrameIndex);
		LastFrameIndex = FrameIndex;
	}
}

void UIRSensorComponent::PrepareCapture()
{
	EnsureTargets();
	Capture->FOVAngle = GetEffectiveFOV();

	if (!AppliedTrim.IsSet() || AppliedTrim.GetValue() != bTrimCapture)
	{
		ApplyCaptureConfiguration();
	}
}

bool UIRSensorComponent::RenderFrameNow(int64 FrameIndex)
{
	if (!Capture || !SignalMID)
	{
		UE_LOG(LogInfraredSensor, Warning, TEXT("%s: RenderFrameNow needs a sensor that has begun play and has a signal material; nothing rendered."), *GetReadableName());
		return false;
	}

	PrepareCapture();
	RenderSensorFrame(FrameIndex);
	return true;
}

#if WITH_EDITOR
void UIRSensorComponent::PostEditChangeProperty(FPropertyChangedEvent& PropertyChangedEvent)
{
	Super::PostEditChangeProperty(PropertyChangedEvent);

	// Choosing a preset in the details panel fills in its values.
	if (PropertyChangedEvent.GetPropertyName() == GET_MEMBER_NAME_CHECKED(UIRSensorComponent, SensorPreset))
	{
		ApplySensorPresetRow(SensorPreset);
	}
}
#endif

void UIRSensorComponent::NotifySettingsChanged()
{
	OnSettingsChanged.Broadcast(this);
}

bool UIRSensorComponent::ApplySensorPresetRow(FName PresetName)
{
	const UDataTable* Table = GetDefault<UIRSensorSettings>()->LoadSensorPresetTable();
	const FIRSensorPresetRow* Row = Table ? Table->FindRow<FIRSensorPresetRow>(PresetName, TEXT("UIRSensorComponent::ApplySensorPreset"), false) : nullptr;
	if (!Row)
	{
		UE_LOG(LogInfraredSensor, Warning, TEXT("%s: sensor preset '%s' not found in %s."), *GetReadableName(), *PresetName.ToString(), Table ? *Table->GetName() : TEXT("the preset table (missing; see Project Settings, Plugins, IR Sensor)"));
		return false;
	}

	SensorPreset = PresetName;
	SensorResolution = FIntPoint(
		FMath::Clamp(Row->DetectorX, MinDetectorSize, MaxDetectorSize),
		FMath::Clamp(Row->DetectorY, MinDetectorSize, MaxDetectorSize));
	FrameRateHz = FIRParamRange::ClampFinite(Row->FrameRateHz, MinFrameRateHz, MaxFrameRateHz, FrameRateHz);
	NETD = FIRParamRange::ClampFinite(Row->NETD_K, 0.0f, MaxNETD, NETD);
	BaseFOV = FIRParamRange::ClampFinite(Row->HFOVDeg, MinBaseFOV, MaxBaseFOV, BaseFOV);
	return true;
}

bool UIRSensorComponent::ApplySensorPreset(FName PresetName)
{
	if (!ApplySensorPresetRow(PresetName))
	{
		return false;
	}
	NotifySettingsChanged();
	return true;
}

TArray<FName> UIRSensorComponent::GetSensorPresetNames() const
{
	const UDataTable* Table = GetDefault<UIRSensorSettings>()->LoadSensorPresetTable();
	return Table ? Table->GetRowNames() : TArray<FName>();
}

void UIRSensorComponent::SetFidelity(EIRFidelity NewFidelity)
{
	const int32 Factor = FIRFidelity::SupersampleFactor(NewFidelity);
	if (Factor > 0)
	{
		SetSupersampleFactor(Factor);
	}
}

EIRFidelity UIRSensorComponent::GetFidelity() const
{
	return FIRFidelity::FromSupersampleFactor(SupersampleFactor);
}

void UIRSensorComponent::SetSensorResolution(FIntPoint NewResolution)
{
	const FIntPoint Clamped(
		FMath::Clamp(NewResolution.X, MinDetectorSize, MaxDetectorSize),
		FMath::Clamp(NewResolution.Y, MinDetectorSize, MaxDetectorSize));
	if (Clamped != SensorResolution)
	{
		SensorResolution = Clamped;
		NotifySettingsChanged();
	}
}

void UIRSensorComponent::SetSupersampleFactor(int32 NewFactor)
{
	const int32 Clamped = FMath::Clamp(NewFactor, MinSupersampleFactor, MaxSupersampleFactor);
	if (Clamped != SupersampleFactor)
	{
		SupersampleFactor = Clamped;
		NotifySettingsChanged();
	}
}

int32 UIRSensorComponent::GetEffectiveSupersampleFactor() const
{
	const int32 Requested = FMath::Clamp(SupersampleFactor, MinSupersampleFactor, MaxSupersampleFactor);
	return FIRSampling::CapSupersampleFactor(GetClampedDetector(), Requested, GetDefault<UIRSensorSettings>()->GetMaxRenderPixels());
}

void UIRSensorComponent::SetFrameRateHz(float NewRateHz)
{
	const float Clamped = FIRParamRange::ClampFinite(NewRateHz, MinFrameRateHz, MaxFrameRateHz, FrameRateHz);
	if (Clamped != FrameRateHz)
	{
		FrameRateHz = Clamped;
		NotifySettingsChanged();
	}
}

void UIRSensorComponent::SetTrimCapture(bool bTrim)
{
	if (bTrim != bTrimCapture)
	{
		bTrimCapture = bTrim;
		ApplyCaptureConfiguration();
		NotifySettingsChanged();
	}
}

void UIRSensorComponent::SetBaseFOV(float NewBaseFOV)
{
	const float Clamped = FIRParamRange::ClampFinite(NewBaseFOV, MinBaseFOV, MaxBaseFOV, BaseFOV);
	if (Clamped != BaseFOV)
	{
		BaseFOV = Clamped;
		NotifySettingsChanged();
	}
}

void UIRSensorComponent::SetZoom(float NewZoom)
{
	const float Clamped = FIRParamRange::ClampFinite(NewZoom, ZoomMin, FMath::Max(ZoomMin, ZoomMax), Zoom);
	if (Clamped != Zoom)
	{
		Zoom = Clamped;
		NotifySettingsChanged();
	}
}

void UIRSensorComponent::SetZoomLimits(float NewZoomMin, float NewZoomMax)
{
	const float Min = FIRParamRange::ClampFinite(NewZoomMin, MinZoom, MaxZoom, ZoomMin);
	const float Max = FMath::Max(Min, FIRParamRange::ClampFinite(NewZoomMax, MinZoom, MaxZoom, ZoomMax));
	const float ClampedZoom = FMath::Clamp(Zoom, Min, Max);
	if (Min != ZoomMin || Max != ZoomMax || ClampedZoom != Zoom)
	{
		ZoomMin = Min;
		ZoomMax = Max;
		Zoom = ClampedZoom;
		NotifySettingsChanged();
	}
}

float UIRSensorComponent::GetEffectiveFOV() const
{
	return FInfraredSensorMath::ComputeFOV(FMath::Clamp(BaseFOV, MinBaseFOV, MaxBaseFOV), Zoom, ZoomMin, ZoomMax);
}

void UIRSensorComponent::SetNETD(float NewNETD)
{
	const float Clamped = FIRParamRange::ClampFinite(NewNETD, 0.0f, MaxNETD, NETD);
	if (Clamped != NETD)
	{
		NETD = Clamped;
		NotifySettingsChanged();
	}
}

void UIRSensorComponent::SetNoiseSeed(int32 NewSeed)
{
	const int32 Clamped = FMath::Clamp(NewSeed, 0, MaxNoiseSeed);
	if (Clamped != NoiseSeed)
	{
		NoiseSeed = Clamped;
		NotifySettingsChanged();
	}
}

void UIRSensorComponent::SetPalette(EIRPalette NewPalette)
{
	if (NewPalette != Palette)
	{
		Palette = NewPalette;
		NotifySettingsChanged();
	}
}

void UIRSensorComponent::SetGain(float NewGain)
{
	const float Clamped = FIRParamRange::ClampFinite(NewGain, 0.0f, MaxGain, Gain);
	if (Clamped != Gain)
	{
		Gain = Clamped;
		NotifySettingsChanged();
	}
}

void UIRSensorComponent::SetLevel(float NewLevel)
{
	const float Clamped = FIRParamRange::ClampFinite(NewLevel, MinLevel, MaxLevel, Level);
	if (Clamped != Level)
	{
		Level = Clamped;
		NotifySettingsChanged();
	}
}

void UIRSensorComponent::SetThermalSpan(float NewSpan)
{
	const float Clamped = FIRParamRange::ClampFinite(NewSpan, MinThermalSpan, MaxThermalSpan, ThermalSpan);
	if (Clamped != ThermalSpan)
	{
		ThermalSpan = Clamped;
		NotifySettingsChanged();
	}
}

void UIRSensorComponent::SetProviderMode(EIRProviderMode NewMode)
{
	if (NewMode != ProviderMode)
	{
		ProviderMode = NewMode;
		NotifySettingsChanged();
	}
}

void UIRSensorComponent::AddFrameSink(TScriptInterface<IIRFrameSink> Sink)
{
	if (UObject* Object = Sink.GetObject())
	{
		FrameSinks.AddUnique(Object);
	}
}

void UIRSensorComponent::RemoveFrameSink(TScriptInterface<IIRFrameSink> Sink)
{
	FrameSinks.Remove(Sink.GetObject());
}

FIntPoint UIRSensorComponent::GetClampedDetector() const
{
	return FIntPoint(
		FMath::Clamp(SensorResolution.X, MinDetectorSize, MaxDetectorSize),
		FMath::Clamp(SensorResolution.Y, MinDetectorSize, MaxDetectorSize));
}

float UIRSensorComponent::GetClampedFrameRateHz() const
{
	return FMath::Clamp(FrameRateHz, MinFrameRateHz, MaxFrameRateHz);
}

void UIRSensorComponent::CreateCapture()
{
	if (Capture || !GetOwner())
	{
		return;
	}

	Capture = NewObject<USceneCaptureComponent2D>(GetOwner(), NAME_None, RF_Transient);

	// Stage 1 runs at the "Replacing the Tonemapper" location; the HDR source keeps its output
	// linear and unclamped (docs/design.md section 2.2).
	Capture->CaptureSource = ESceneCaptureSource::SCS_FinalColorHDR;

	// Captures are triggered on sensor frame ticks, not every rendered frame (section 5.1). Set
	// before registration, so the capture never schedules one on its own.
	Capture->bCaptureEveryFrame = false;
	Capture->bCaptureOnMovement = false;

	// Required once capture every frame is off: the engine adds post-process materials only to
	// views that have a view state (UMaterialInterface::OverrideBlendableSettings), and a scene
	// capture keeps one only with bCaptureEveryFrame or bAlwaysPersistRenderingState. Without
	// it, M_IRSignal is skipped silently and the capture writes plain scene colour.
	Capture->bAlwaysPersistRenderingState = true;

	Capture->SetupAttachment(this);
	Capture->RegisterComponent();
}

void UIRSensorComponent::EnsureTargets()
{
	const FIntPoint Detector = GetClampedDetector();
	const int32 Requested = FMath::Clamp(SupersampleFactor, MinSupersampleFactor, MaxSupersampleFactor);
	const int32 Effective = GetEffectiveSupersampleFactor();
	const FIntPoint Render = FIRSampling::RenderResolution(Detector, Effective);

	// The render-pixel cap protects video memory (docs/design.md section 2.2); say so once per change.
	if (Effective < Requested && LoggedCappedFactor != Requested)
	{
		UE_LOG(LogInfraredSensor, Display, TEXT("%s: supersample factor %d at %dx%d exceeds the render-pixel cap (%.2f MP); rendering at %d."), *GetReadableName(), Requested, Detector.X, Detector.Y, GetDefault<UIRSensorSettings>()->MaxRenderMegapixels, Effective);
		LoggedCappedFactor = Requested;
	}
	else if (Effective == Requested)
	{
		LoggedCappedFactor = 0;
	}

	// Stage 1 is 32-bit float so range keeps a relative precision at every distance (16-bit
	// float spaces values 16 m apart at 20 km; docs/design.md section 3.1); the radiometric
	// output holds absolute kelvin and needs 32-bit float too. Stage 2 reads the signal with
	// exact texel loads, so only the display target is filtered (bilinear, for the display
	// widget).
	SignalTarget = EnsureTarget(this, SignalTarget, Render, RTF_RGBA32f, TF_Nearest);
	RadiometricTarget = EnsureTarget(this, RadiometricTarget, Detector, RTF_RGBA32f, TF_Nearest);
	DisplayTarget = EnsureTarget(this, DisplayTarget, Detector, RTF_RGBA16f, TF_Bilinear);

	if (Capture && Capture->TextureTarget != SignalTarget)
	{
		Capture->TextureTarget = SignalTarget;
	}
}

void UIRSensorComponent::ApplyCaptureConfiguration()
{
	if (!Capture)
	{
		return;
	}

	// Start from the capture's own flags every time, so switching back and forth is exact.
	if (!UntrimmedShowFlags.IsSet())
	{
		UntrimmedShowFlags = Capture->ShowFlags;
	}
	Capture->ShowFlags = UntrimmedShowFlags.GetValue();

	// No anti-aliasing in either configuration (docs/design.md section 2.2). With it, the capture
	// filters the stage 1 output after M_IRSignal has written it, blending class IDs, offsets,
	// and ranges between neighbouring pixels at edges (measured: class 0.1 and 1.9 either side
	// of a class 0 to 2 edge). A temporal method would also jitter the projection per capture.
	Capture->ShowFlags.SetAntiAliasing(false);

	if (bTrimCapture)
	{
		for (const TCHAR* FlagName : TrimmedShowFlagNames)
		{
			const int32 FlagIndex = FEngineShowFlags::FindIndexByName(FlagName);
			if (FlagIndex != INDEX_NONE)
			{
				Capture->ShowFlags.SetSingleFlag(FlagIndex, false);
			}
			else
			{
				UE_LOG(LogInfraredSensor, Warning, TEXT("Show flag '%s' not found in this engine version; not trimmed."), FlagName);
			}
		}
	}

	// Fixed exposure (manual, bias 0, no physical-camera exposure) and no bloom, so values the
	// signal reads from scene colour are not rescaled or haloed (docs/design.md section 2.2).
	FPostProcessSettings& Settings = Capture->PostProcessSettings;
	Settings.bOverride_AutoExposureMethod = bTrimCapture;
	Settings.AutoExposureMethod = EAutoExposureMethod::AEM_Manual;
	Settings.bOverride_AutoExposureBias = bTrimCapture;
	Settings.AutoExposureBias = 0.0f;
	Settings.bOverride_AutoExposureApplyPhysicalCameraExposure = bTrimCapture;
	Settings.AutoExposureApplyPhysicalCameraExposure = false;
	Settings.bOverride_BloomIntensity = bTrimCapture;
	Settings.BloomIntensity = 0.0f;

	AppliedTrim = bTrimCapture;
}

void UIRSensorComponent::CreateMaterialInstances()
{
	SignalMID = nullptr;
	RadiometricMID = nullptr;
	DisplayMID = nullptr;

	const FString Owner = GetReadableName();

	if (Capture && SignalMaterial)
	{
		// A dynamic instance is needed so the runtime class lookup texture can be bound as a
		// texture parameter (a Material Parameter Collection holds no textures).
		SignalMID = UMaterialInstanceDynamic::Create(SignalMaterial.Get(), this);
		Capture->PostProcessSettings.WeightedBlendables.Array.Empty();
		Capture->PostProcessSettings.AddBlendable(SignalMID, 1.0f);

		ValidateParameters(SignalMID, FIRMaterialParams::SignalScalars, FIRMaterialParams::SignalTextures, Owner);
	}
	else
	{
		UE_LOG(LogInfraredSensor, Warning, TEXT("%s: no SignalMaterial assigned; the sensor renders nothing."), *Owner);
	}

	if (SensorStageMaterial)
	{
		RadiometricMID = UMaterialInstanceDynamic::Create(SensorStageMaterial.Get(), this);
		RadiometricMID->SetScalarParameterValue(FIRMaterialParams::OutputMode, 0.0f);
		DisplayMID = UMaterialInstanceDynamic::Create(SensorStageMaterial.Get(), this);
		DisplayMID->SetScalarParameterValue(FIRMaterialParams::OutputMode, 1.0f);

		ValidateParameters(DisplayMID, FIRMaterialParams::StageScalars, FIRMaterialParams::StageTextures, Owner);
	}
	else
	{
		UE_LOG(LogInfraredSensor, Warning, TEXT("%s: no SensorStageMaterial assigned; the radiometric and display targets stay empty."), *Owner);
	}
}

AIRThermalEnvironment* UIRSensorComponent::ResolveEnvironment()
{
	if (!Environment.IsValid())
	{
		Environment = AIRThermalEnvironment::FindForWorld(GetWorld());
		if (!Environment.IsValid() && !bWarnedNoEnvironment)
		{
			UE_LOG(LogInfraredSensor, Warning, TEXT("%s: no IR Thermal Environment in this world; the signal falls back to scene luminance."), *GetReadableName());
			bWarnedNoEnvironment = true;
		}
	}
	return Environment.Get();
}

void UIRSensorComponent::UpdateMaterialInstances(int64 FrameIndex)
{
	// Properties can also be written directly (details panel, Sequencer), so clamp again here.
	const float SafeThermalSpan = FMath::Clamp(ThermalSpan, MinThermalSpan, MaxThermalSpan);
	const FIntPoint Detector = GetClampedDetector();

	if (SignalMID)
	{
		// Projection for the slant range (FIRGeometry::SlantRangeMeters). FOVAngle is
		// horizontal; the vertical tangent follows from the detector aspect ratio.
		const float TanHalfX = FMath::Tan(FMath::DegreesToRadians(Capture->FOVAngle * 0.5f));
		const float TanHalfY = TanHalfX * static_cast<float>(Detector.Y) / static_cast<float>(Detector.X);
		SignalMID->SetScalarParameterValue(FIRMaterialParams::TanHalfFovX, TanHalfX);
		SignalMID->SetScalarParameterValue(FIRMaterialParams::TanHalfFovY, TanHalfY);
		SignalMID->SetScalarParameterValue(FIRMaterialParams::ProviderMode, static_cast<float>(static_cast<uint8>(ProviderMode)));
		SignalMID->SetScalarParameterValue(FIRMaterialParams::ThermalSpan, SafeThermalSpan);

		// The class lookup is shared world state; without it the material uses its luminance
		// fallback (NumClasses 0).
		const AIRThermalEnvironment* Env = ResolveEnvironment();
		UTexture2D* ClassLUT = Env ? Env->GetClassLUT() : nullptr;
		SignalMID->SetScalarParameterValue(FIRMaterialParams::NumClasses, ClassLUT ? static_cast<float>(Env->GetNumClasses()) : 0.0f);
		if (ClassLUT)
		{
			SignalMID->SetTextureParameterValue(FIRMaterialParams::ClassLUT, ClassLUT);
		}
	}

	const uint32 FrameBits = static_cast<uint32>(FrameIndex) & FloatExactMask;
	const uint32 SeedBits = static_cast<uint32>(FMath::Clamp(NoiseSeed, 0, MaxNoiseSeed));

	for (UMaterialInstanceDynamic* Stage : { RadiometricMID.Get(), DisplayMID.Get() })
	{
		if (!Stage)
		{
			continue;
		}
		Stage->SetTextureParameterValue(FIRMaterialParams::Signal, SignalTarget);
		Stage->SetScalarParameterValue(FIRMaterialParams::DetectorX, static_cast<float>(Detector.X));
		Stage->SetScalarParameterValue(FIRMaterialParams::DetectorY, static_cast<float>(Detector.Y));
		Stage->SetScalarParameterValue(FIRMaterialParams::SupersampleFactor, static_cast<float>(GetEffectiveSupersampleFactor()));
		Stage->SetScalarParameterValue(FIRMaterialParams::FrameIndex, static_cast<float>(FrameBits));
		Stage->SetScalarParameterValue(FIRMaterialParams::NoiseSeed, static_cast<float>(SeedBits));
		Stage->SetScalarParameterValue(FIRMaterialParams::NETD, FMath::Clamp(NETD, 0.0f, MaxNETD));
		Stage->SetScalarParameterValue(FIRMaterialParams::Gain, FMath::Clamp(Gain, 0.0f, MaxGain));
		Stage->SetScalarParameterValue(FIRMaterialParams::Level, FMath::Clamp(Level, MinLevel, MaxLevel));
		Stage->SetScalarParameterValue(FIRMaterialParams::ThermalSpan, SafeThermalSpan);
		Stage->SetScalarParameterValue(FIRMaterialParams::PaletteIndex, static_cast<float>(static_cast<uint8>(Palette)));
	}
}

void UIRSensorComponent::RenderSensorFrame(int64 FrameIndex)
{
	if (!SignalMID)
	{
		return;
	}

	UpdateMaterialInstances(FrameIndex);
	UE_LOG(LogInfraredSensor, Verbose, TEXT("%s: frame %lld"), *GetReadableName(), FrameIndex);

	// Stage 1, then stage 2. Both are queued to the render thread in this order, so the draws
	// read this frame's capture.
	Capture->CaptureScene();
	if (RadiometricMID)
	{
		UKismetRenderingLibrary::DrawMaterialToRenderTarget(this, RadiometricTarget, RadiometricMID);
	}
	if (DisplayMID)
	{
		UKismetRenderingLibrary::DrawMaterialToRenderTarget(this, DisplayTarget, DisplayMID);
	}

	NotifyFrameSinks(FrameIndex);
}

FIRSensorSnapshot UIRSensorComponent::MakeSnapshot() const
{
	FIRSensorSnapshot Snapshot;
	Snapshot.SensorPreset = SensorPreset;
	Snapshot.Detector = GetClampedDetector();
	Snapshot.SupersampleFactor = GetEffectiveSupersampleFactor();
	Snapshot.FrameRateHz = GetClampedFrameRateHz();
	Snapshot.HorizontalFovDeg = GetEffectiveFOV();
	Snapshot.Provider = ProviderMode;
	Snapshot.NETD = FMath::Clamp(NETD, 0.0f, MaxNETD);
	Snapshot.Gain = FMath::Clamp(Gain, 0.0f, MaxGain);
	Snapshot.Level = FMath::Clamp(Level, MinLevel, MaxLevel);
	Snapshot.ThermalSpan = FMath::Clamp(ThermalSpan, MinThermalSpan, MaxThermalSpan);
	Snapshot.Palette = Palette;
	Snapshot.NoiseSeed = FMath::Clamp(NoiseSeed, 0, MaxNoiseSeed);
	Snapshot.bTrimCapture = bTrimCapture;

	const AIRThermalEnvironment* Env = Environment.IsValid() ? Environment.Get() : AIRThermalEnvironment::FindForWorld(GetWorld());
	Snapshot.AmbientC = Env ? Env->GetAmbientTemp() : std::numeric_limits<float>::quiet_NaN();
	Snapshot.Profile = (Env && Env->GetScenarioProfile()) ? Env->GetScenarioProfile()->GetName() : FString();
	return Snapshot;
}

void UIRSensorComponent::NotifyFrameSinks(int64 FrameIndex)
{
	if (FrameSinks.Num() == 0)
	{
		return;
	}

	const UIRSimClockSubsystem* Clock = GetWorld() ? GetWorld()->GetSubsystem<UIRSimClockSubsystem>() : nullptr;

	FIRSensorFrame Frame;
	Frame.Sensor = this;
	Frame.FrameIndex = FrameIndex;
	Frame.SimTimeSeconds = Clock ? Clock->GetSimTimeSeconds() : 0.0;
	Frame.Pose = GetComponentTransform();
	Frame.HorizontalFovDeg = Capture->FOVAngle;
	Frame.DisplayTarget = DisplayTarget;
	Frame.RadiometricTarget = RadiometricTarget;
	Frame.Settings = MakeSnapshot();

	// Copy first: a sink may add or remove sinks while it runs.
	const TArray<TWeakObjectPtr<UObject>> Sinks = FrameSinks;
	for (const TWeakObjectPtr<UObject>& Weak : Sinks)
	{
		if (IIRFrameSink* Sink = Cast<IIRFrameSink>(Weak.Get()))
		{
			Sink->OnSensorFrame(Frame);
		}
	}
	FrameSinks.RemoveAll([](const TWeakObjectPtr<UObject>& Weak)
		{ return !Weak.IsValid(); });
}
