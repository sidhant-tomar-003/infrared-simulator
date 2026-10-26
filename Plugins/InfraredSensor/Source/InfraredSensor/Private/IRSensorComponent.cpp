#include "IRSensorComponent.h"
#include "InfraredSensorMath.h"
#include "InfraredSensorModule.h"
#include "IRFrameSink.h"
#include "IRMath.h"
#include "IRSimClockSubsystem.h"
#include "IRThermalEnvironment.h"

#include "Components/SceneCaptureComponent2D.h"
#include "Engine/Texture2D.h"
#include "Engine/TextureRenderTarget2D.h"
#include "Engine/World.h"
#include "Kismet/KismetRenderingLibrary.h"
#include "MaterialTypes.h" // FHashedMaterialParameterInfo
#include "Materials/MaterialInstanceDynamic.h"
#include "Materials/MaterialInterface.h"
#include "UObject/ConstructorHelpers.h"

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
	static ConstructorHelpers::FObjectFinder<UMaterialInterface> DefaultSignal(TEXT("/InfraredSensor/M_IRSignal.M_IRSignal"));
	static ConstructorHelpers::FObjectFinder<UMaterialInterface> DefaultSensorStage(TEXT("/InfraredSensor/M_IRSensorStage.M_IRSensorStage"));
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

	EnsureTargets();
	Capture->FOVAngle = FInfraredSensorMath::ComputeFOV(BaseFOV, Zoom, ZoomMin, ZoomMax);

	if (!AppliedTrim.IsSet() || AppliedTrim.GetValue() != bTrimCapture)
	{
		ApplyCaptureConfiguration();
	}

	// Render only when this sensor's frame index advances; otherwise hold the last frame.
	const UIRSimClockSubsystem* Clock = GetWorld() ? GetWorld()->GetSubsystem<UIRSimClockSubsystem>() : nullptr;
	const int64 FrameIndex = Clock ? Clock->GetFrameIndex(GetClampedFrameRateHz()) : LastFrameIndex + 1;
	if (FrameIndex != LastFrameIndex || bRenderEveryTick)
	{
		RenderSensorFrame(FrameIndex);
		LastFrameIndex = FrameIndex;
	}
}

void UIRSensorComponent::SetSensorResolution(FIntPoint NewResolution)
{
	SensorResolution = FIntPoint(
		FMath::Clamp(NewResolution.X, MinDetectorSize, MaxDetectorSize),
		FMath::Clamp(NewResolution.Y, MinDetectorSize, MaxDetectorSize));
}

void UIRSensorComponent::SetTrimCapture(bool bTrim)
{
	bTrimCapture = bTrim;
	ApplyCaptureConfiguration();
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

int32 UIRSensorComponent::GetClampedSupersampleFactor() const
{
	return FMath::Clamp(SupersampleFactor, MinSupersampleFactor, MaxSupersampleFactor);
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
	const FIntPoint Render = FIRSampling::RenderResolution(Detector, GetClampedSupersampleFactor());

	// Stage 1 carries offsets in 16-bit float (docs/design.md section 3.1); the radiometric
	// output holds absolute kelvin and needs 32-bit float. Stage 2 reads the signal with exact
	// texel loads, so only the display target is filtered (bilinear, for the display widget).
	SignalTarget = EnsureTarget(this, SignalTarget, Render, RTF_RGBA16f, TF_Nearest);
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

		const TCHAR* const SignalScalars[] = { TEXT("TanHalfFovX"), TEXT("TanHalfFovY"), TEXT("ProviderMode"), TEXT("ThermalSpan"), TEXT("NumClasses") };
		const TCHAR* const SignalTextures[] = { TEXT("ClassLUT") };
		ValidateParameters(SignalMID, SignalScalars, SignalTextures, Owner);
	}
	else
	{
		UE_LOG(LogInfraredSensor, Warning, TEXT("%s: no SignalMaterial assigned; the sensor renders nothing."), *Owner);
	}

	if (SensorStageMaterial)
	{
		RadiometricMID = UMaterialInstanceDynamic::Create(SensorStageMaterial.Get(), this);
		RadiometricMID->SetScalarParameterValue(TEXT("OutputMode"), 0.0f);
		DisplayMID = UMaterialInstanceDynamic::Create(SensorStageMaterial.Get(), this);
		DisplayMID->SetScalarParameterValue(TEXT("OutputMode"), 1.0f);

		const TCHAR* const StageScalars[] = { TEXT("DetectorX"), TEXT("DetectorY"), TEXT("SupersampleFactor"), TEXT("FrameIndex"), TEXT("NoiseSeed"), TEXT("NETD"), TEXT("Gain"), TEXT("Level"), TEXT("ThermalSpan"), TEXT("PaletteIndex"), TEXT("OutputMode") };
		const TCHAR* const StageTextures[] = { TEXT("Signal") };
		ValidateParameters(DisplayMID, StageScalars, StageTextures, Owner);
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
	const float SafeThermalSpan = FMath::Max(ThermalSpan, 0.01f);
	const FIntPoint Detector = GetClampedDetector();

	if (SignalMID)
	{
		// Projection for the slant range (FIRGeometry::SlantRangeMeters). FOVAngle is
		// horizontal; the vertical tangent follows from the detector aspect ratio.
		const float TanHalfX = FMath::Tan(FMath::DegreesToRadians(Capture->FOVAngle * 0.5f));
		const float TanHalfY = TanHalfX * static_cast<float>(Detector.Y) / static_cast<float>(Detector.X);
		SignalMID->SetScalarParameterValue(TEXT("TanHalfFovX"), TanHalfX);
		SignalMID->SetScalarParameterValue(TEXT("TanHalfFovY"), TanHalfY);
		SignalMID->SetScalarParameterValue(TEXT("ProviderMode"), static_cast<float>(static_cast<uint8>(ProviderMode)));
		SignalMID->SetScalarParameterValue(TEXT("ThermalSpan"), SafeThermalSpan);

		// The class lookup is shared world state; without it the material uses its luminance
		// fallback (NumClasses 0).
		const AIRThermalEnvironment* Env = ResolveEnvironment();
		UTexture2D* ClassLUT = Env ? Env->GetClassLUT() : nullptr;
		SignalMID->SetScalarParameterValue(TEXT("NumClasses"), ClassLUT ? static_cast<float>(Env->GetNumClasses()) : 0.0f);
		if (ClassLUT)
		{
			SignalMID->SetTextureParameterValue(TEXT("ClassLUT"), ClassLUT);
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
		Stage->SetTextureParameterValue(TEXT("Signal"), SignalTarget);
		Stage->SetScalarParameterValue(TEXT("DetectorX"), static_cast<float>(Detector.X));
		Stage->SetScalarParameterValue(TEXT("DetectorY"), static_cast<float>(Detector.Y));
		Stage->SetScalarParameterValue(TEXT("SupersampleFactor"), static_cast<float>(GetClampedSupersampleFactor()));
		Stage->SetScalarParameterValue(TEXT("FrameIndex"), static_cast<float>(FrameBits));
		Stage->SetScalarParameterValue(TEXT("NoiseSeed"), static_cast<float>(SeedBits));
		Stage->SetScalarParameterValue(TEXT("NETD"), FMath::Clamp(NETD, 0.0f, 1.0f));
		Stage->SetScalarParameterValue(TEXT("Gain"), Gain);
		Stage->SetScalarParameterValue(TEXT("Level"), Level);
		Stage->SetScalarParameterValue(TEXT("ThermalSpan"), SafeThermalSpan);
		Stage->SetScalarParameterValue(TEXT("PaletteIndex"), static_cast<float>(PaletteIndex));
	}
}

void UIRSensorComponent::RenderSensorFrame(int64 FrameIndex)
{
	if (!SignalMID)
	{
		return;
	}

	UpdateMaterialInstances(FrameIndex);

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
