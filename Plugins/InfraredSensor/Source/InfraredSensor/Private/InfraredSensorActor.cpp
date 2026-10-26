#include "InfraredSensorActor.h"
#include "InfraredSensorMath.h"
#include "InfraredSensorModule.h"
#include "InfraredScenarioTypes.h"
#include "IRMath.h"
#include "IRSimClockSubsystem.h"

#include "Components/SceneCaptureComponent2D.h"
#include "Engine/DataTable.h"
#include "Engine/Texture2D.h"
#include "Engine/TextureRenderTarget2D.h"
#include "Engine/World.h"
#include "Kismet/KismetMaterialLibrary.h"
#include "Kismet/KismetRenderingLibrary.h"
#include "Materials/MaterialInstanceDynamic.h"
#include "Materials/MaterialInterface.h"
#include "MaterialTypes.h" // FHashedMaterialParameterInfo
#include "Materials/MaterialParameterCollection.h"
#include "Math/Float16Color.h"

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

/** Returns a render target of the given size and format, creating or resizing as needed. */
UTextureRenderTarget2D* EnsureTarget(UObject* Outer, UTextureRenderTarget2D* Existing, const FIntPoint& Size, ETextureRenderTargetFormat Format)
{
	if (!Existing)
	{
		return UKismetRenderingLibrary::CreateRenderTarget2D(Outer, Size.X, Size.Y, Format);
	}
	if (Existing->SizeX != Size.X || Existing->SizeY != Size.Y)
	{
		Existing->ResizeTarget(Size.X, Size.Y);
	}
	return Existing;
}
} // namespace

AInfraredSensor::AInfraredSensor()
{
	PrimaryActorTick.bCanEverTick = true;

	CaptureComponent = CreateDefaultSubobject<USceneCaptureComponent2D>(TEXT("CaptureComponent"));
	RootComponent = CaptureComponent;

	// Stage 1 runs at the "Replacing the Tonemapper" location; the HDR source keeps its output
	// linear and unclamped (docs/design.md section 2.2).
	CaptureComponent->CaptureSource = ESceneCaptureSource::SCS_FinalColorHDR;

	// Captures are triggered on sensor frame ticks, not every rendered frame (section 5.1).
	CaptureComponent->bCaptureEveryFrame = false;
	CaptureComponent->bCaptureOnMovement = false;

	// Required once capture every frame is off: the engine adds post-process materials only to
	// views that have a view state (UMaterialInterface::OverrideBlendableSettings), and a scene
	// capture keeps one only with bCaptureEveryFrame or bAlwaysPersistRenderingState. Without
	// it, M_IRSignal is skipped silently and the capture writes plain scene colour.
	CaptureComponent->bAlwaysPersistRenderingState = true;
}

void AInfraredSensor::BeginPlay()
{
	Super::BeginPlay();

	// Re-applied here because actors placed before Phase 3 can carry serialized component
	// values (Final Color LDR, capture every frame) that override the constructor defaults.
	CaptureComponent->CaptureSource = ESceneCaptureSource::SCS_FinalColorHDR;
	CaptureComponent->bCaptureEveryFrame = false;
	CaptureComponent->bCaptureOnMovement = false;
	CaptureComponent->bAlwaysPersistRenderingState = true;

	EnsureTargets();
	ApplyCaptureConfiguration();
	CreateMaterialInstances();
	RebuildClassLUT();
	BuiltProfile = ScenarioProfile;
	LastFrameIndex = -1;
}

void AInfraredSensor::Tick(float DeltaSeconds)
{
	Super::Tick(DeltaSeconds);

	EnsureTargets();
	CaptureComponent->FOVAngle = FInfraredSensorMath::ComputeFOV(BaseFOV, Zoom, ZoomMin, ZoomMax);

	if (!AppliedTrim.IsSet() || AppliedTrim.GetValue() != bTrimCapture)
	{
		ApplyCaptureConfiguration();
	}

	// Rebuild the class lookup only when the bound profile changes, not every frame.
	if (ScenarioProfile != BuiltProfile)
	{
		RebuildClassLUT();
		BuiltProfile = ScenarioProfile;
	}

	UpdateParameterCollection();

	// Render only when this sensor's frame index advances; otherwise hold the last frame.
	const UIRSimClockSubsystem* Clock = GetWorld() ? GetWorld()->GetSubsystem<UIRSimClockSubsystem>() : nullptr;
	const int64 FrameIndex = Clock ? Clock->GetFrameIndex(GetClampedFrameRateHz()) : LastFrameIndex + 1;
	if (FrameIndex != LastFrameIndex || bRenderEveryTick)
	{
		RenderSensorFrame(FrameIndex);
		LastFrameIndex = FrameIndex;
	}
}

void AInfraredSensor::SetSensorResolution(FIntPoint NewResolution)
{
	SensorResolution = FIntPoint(
		FMath::Clamp(NewResolution.X, MinDetectorSize, MaxDetectorSize),
		FMath::Clamp(NewResolution.Y, MinDetectorSize, MaxDetectorSize));
}

void AInfraredSensor::SetTrimCapture(bool bTrim)
{
	bTrimCapture = bTrim;
	ApplyCaptureConfiguration();
}

UTextureRenderTarget2D* AInfraredSensor::GetDisplayTarget() const
{
	return RenderTarget ? RenderTarget.Get() : RuntimeDisplayTarget.Get();
}

FIntPoint AInfraredSensor::GetClampedDetector() const
{
	return FIntPoint(
		FMath::Clamp(SensorResolution.X, MinDetectorSize, MaxDetectorSize),
		FMath::Clamp(SensorResolution.Y, MinDetectorSize, MaxDetectorSize));
}

int32 AInfraredSensor::GetClampedSupersampleFactor() const
{
	return FMath::Clamp(SupersampleFactor, MinSupersampleFactor, MaxSupersampleFactor);
}

float AInfraredSensor::GetClampedFrameRateHz() const
{
	return FMath::Clamp(FrameRateHz, MinFrameRateHz, MaxFrameRateHz);
}

void AInfraredSensor::EnsureTargets()
{
	const FIntPoint Detector = GetClampedDetector();
	const FIntPoint Render = FIRSampling::RenderResolution(Detector, GetClampedSupersampleFactor());

	// Stage 1 carries offsets in 16-bit float (docs/design.md section 3.1); the radiometric
	// output holds absolute kelvin and needs 32-bit float.
	SignalTarget = EnsureTarget(this, SignalTarget, Render, RTF_RGBA16f);
	RadiometricTarget = EnsureTarget(this, RadiometricTarget, Detector, RTF_RGBA32f);
	if (RenderTarget)
	{
		EnsureTarget(this, RenderTarget, Detector, RTF_RGBA16f);
	}
	else
	{
		RuntimeDisplayTarget = EnsureTarget(this, RuntimeDisplayTarget, Detector, RTF_RGBA16f);
	}

	if (CaptureComponent->TextureTarget != SignalTarget)
	{
		CaptureComponent->TextureTarget = SignalTarget;
	}
}

void AInfraredSensor::ApplyCaptureConfiguration()
{
	// Start from the component's own flags every time, so switching back and forth is exact.
	if (!UntrimmedShowFlags.IsSet())
	{
		UntrimmedShowFlags = CaptureComponent->ShowFlags;
	}
	CaptureComponent->ShowFlags = UntrimmedShowFlags.GetValue();

	if (bTrimCapture)
	{
		for (const TCHAR* FlagName : TrimmedShowFlagNames)
		{
			const int32 FlagIndex = FEngineShowFlags::FindIndexByName(FlagName);
			if (FlagIndex != INDEX_NONE)
			{
				CaptureComponent->ShowFlags.SetSingleFlag(FlagIndex, false);
			}
			else
			{
				UE_LOG(LogInfraredSensor, Warning, TEXT("Show flag '%s' not found in this engine version; not trimmed."), FlagName);
			}
		}
	}

	// Fixed exposure (manual, bias 0, no physical-camera exposure) and no bloom, so values the
	// signal reads from scene colour are not rescaled or haloed (docs/design.md section 2.2).
	FPostProcessSettings& Settings = CaptureComponent->PostProcessSettings;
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

void AInfraredSensor::CreateMaterialInstances()
{
	CaptureComponent->PostProcessSettings.WeightedBlendables.Array.Empty();
	SignalMID = nullptr;
	RadiometricMID = nullptr;
	DisplayMID = nullptr;

	if (SignalMaterial)
	{
		// A dynamic instance is needed so the runtime class lookup texture can be bound as a
		// texture parameter (a Material Parameter Collection holds no textures).
		SignalMID = UMaterialInstanceDynamic::Create(SignalMaterial.Get(), this);
		CaptureComponent->PostProcessSettings.AddBlendable(SignalMID, 1.0f);

		const TCHAR* const SignalScalars[] = { TEXT("TanHalfFovX"), TEXT("TanHalfFovY"), TEXT("ProviderMode"), TEXT("ThermalSpan"), TEXT("NumClasses") };
		const TCHAR* const SignalTextures[] = { TEXT("ClassLUT") };
		ValidateParameters(SignalMID, SignalScalars, SignalTextures, GetName());
	}
	else
	{
		UE_LOG(LogInfraredSensor, Warning, TEXT("%s: no SignalMaterial assigned; the sensor renders nothing."), *GetName());
	}

	if (SensorStageMaterial)
	{
		RadiometricMID = UMaterialInstanceDynamic::Create(SensorStageMaterial.Get(), this);
		RadiometricMID->SetScalarParameterValue(TEXT("OutputMode"), 0.0f);
		DisplayMID = UMaterialInstanceDynamic::Create(SensorStageMaterial.Get(), this);
		DisplayMID->SetScalarParameterValue(TEXT("OutputMode"), 1.0f);

		const TCHAR* const StageScalars[] = { TEXT("DetectorX"), TEXT("DetectorY"), TEXT("SupersampleFactor"), TEXT("FrameIndex"), TEXT("NoiseSeed"), TEXT("NETD"), TEXT("Gain"), TEXT("Level"), TEXT("ThermalSpan"), TEXT("PaletteIndex"), TEXT("OutputMode") };
		const TCHAR* const StageTextures[] = { TEXT("Signal") };
		ValidateParameters(DisplayMID, StageScalars, StageTextures, GetName());
	}
	else
	{
		UE_LOG(LogInfraredSensor, Warning, TEXT("%s: no SensorStageMaterial assigned; the radiometric and display targets stay empty."), *GetName());
	}
}

void AInfraredSensor::RebuildClassLUT()
{
	CachedNumClasses = 0;

	if (!ScenarioProfile)
	{
		return;
	}

	TArray<FIRScenarioClassRow*> RowPtrs;
	ScenarioProfile->GetAllRows<FIRScenarioClassRow>(TEXT("AInfraredSensor::RebuildClassLUT"), RowPtrs);

	TArray<FIRScenarioClassRow> Rows;
	Rows.Reserve(RowPtrs.Num());
	for (const FIRScenarioClassRow* Ptr : RowPtrs)
	{
		if (Ptr)
		{
			Rows.Add(*Ptr);
		}
	}

	TArray<FVector4f> Lut;
	FIRScenarioProfile::BuildClassLUT(Rows, Lut);

	const int32 Num = Lut.Num();
	if (Num == 0)
	{
		return;
	}

	if (!ClassLUTTexture || ClassLUTTexture->GetSizeX() != Num)
	{
		ClassLUTTexture = UTexture2D::CreateTransient(Num, 1, PF_FloatRGBA);
		ClassLUTTexture->Filter = TF_Nearest;
		ClassLUTTexture->AddressX = TA_Clamp;
		ClassLUTTexture->AddressY = TA_Clamp;
		ClassLUTTexture->SRGB = false;
		ClassLUTTexture->NeverStream = true;
	}

	FTexture2DMipMap& Mip = ClassLUTTexture->GetPlatformData()->Mips[0];
	FFloat16Color* Dst = static_cast<FFloat16Color*>(Mip.BulkData.Lock(LOCK_READ_WRITE));
	for (int32 Index = 0; Index < Num; ++Index)
	{
		const FVector4f& C = Lut[Index];
		Dst[Index] = FFloat16Color(FLinearColor(C.X, C.Y, C.Z, C.W));
	}
	Mip.BulkData.Unlock();
	ClassLUTTexture->UpdateResource();

	CachedNumClasses = Num;
}

void AInfraredSensor::UpdateParameterCollection()
{
	// World parameters only. Sensor parameters are set on this sensor's material instances,
	// so several sensors can differ (docs/design.md section 7.1).
	if (ParameterCollection)
	{
		UKismetMaterialLibrary::SetScalarParameterValue(this, ParameterCollection, TEXT("AmbientTemp"), AmbientTemp);
	}
}

void AInfraredSensor::UpdateMaterialInstances(int64 FrameIndex)
{
	const float SafeThermalSpan = FMath::Max(ThermalSpan, 0.01f);
	const FIntPoint Detector = GetClampedDetector();

	if (SignalMID)
	{
		// Projection for the slant range (FIRGeometry::SlantRangeMeters). FOVAngle is
		// horizontal; the vertical tangent follows from the detector aspect ratio.
		const float TanHalfX = FMath::Tan(FMath::DegreesToRadians(CaptureComponent->FOVAngle * 0.5f));
		const float TanHalfY = TanHalfX * static_cast<float>(Detector.Y) / static_cast<float>(Detector.X);
		SignalMID->SetScalarParameterValue(TEXT("TanHalfFovX"), TanHalfX);
		SignalMID->SetScalarParameterValue(TEXT("TanHalfFovY"), TanHalfY);
		SignalMID->SetScalarParameterValue(TEXT("ProviderMode"), static_cast<float>(static_cast<uint8>(ProviderMode)));
		SignalMID->SetScalarParameterValue(TEXT("ThermalSpan"), SafeThermalSpan);
		SignalMID->SetScalarParameterValue(TEXT("NumClasses"), static_cast<float>(CachedNumClasses));
		if (ClassLUTTexture)
		{
			SignalMID->SetTextureParameterValue(TEXT("ClassLUT"), ClassLUTTexture);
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

void AInfraredSensor::RenderSensorFrame(int64 FrameIndex)
{
	if (!SignalMID)
	{
		return;
	}

	UpdateMaterialInstances(FrameIndex);

	// Stage 1, then stage 2. Both are queued to the render thread in this order, so the draws
	// read this frame's capture (verified at the checkpoint build, docs/phase-3-plan.md).
	CaptureComponent->CaptureScene();
	if (RadiometricMID && RadiometricTarget)
	{
		UKismetRenderingLibrary::DrawMaterialToRenderTarget(this, RadiometricTarget, RadiometricMID);
	}
	if (UTextureRenderTarget2D* Display = GetDisplayTarget())
	{
		if (DisplayMID)
		{
			UKismetRenderingLibrary::DrawMaterialToRenderTarget(this, Display, DisplayMID);
		}
	}
}
