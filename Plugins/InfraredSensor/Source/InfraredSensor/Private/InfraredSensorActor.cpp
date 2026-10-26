#include "InfraredSensorActor.h"
#include "InfraredSensorMath.h"
#include "InfraredSensorModule.h"
#include "InfraredScenarioTypes.h"

#include "Components/SceneCaptureComponent2D.h"
#include "Engine/DataTable.h"
#include "Engine/TextureRenderTarget2D.h"
#include "Engine/Texture2D.h"
#include "Kismet/KismetMaterialLibrary.h"
#include "Kismet/KismetRenderingLibrary.h"
#include "Materials/MaterialInstanceDynamic.h"
#include "Materials/MaterialInterface.h"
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
} // namespace

AInfraredSensor::AInfraredSensor()
{
	PrimaryActorTick.bCanEverTick = true;

	CaptureComponent = CreateDefaultSubobject<USceneCaptureComponent2D>(TEXT("CaptureComponent"));
	RootComponent = CaptureComponent;

	// Final Color (LDR) so the IR post-process material is applied and the output is opaque.
	CaptureComponent->CaptureSource = CaptureSource;
	CaptureComponent->bCaptureEveryFrame = true;
	CaptureComponent->bCaptureOnMovement = false;
}

void AInfraredSensor::BeginPlay()
{
	Super::BeginPlay();

	EnsureRenderTarget();
	ApplyCaptureConfiguration();
	ApplyMaterialToCapture();
	RebuildClassLUT();
	BuiltProfile = ScenarioProfile;
	UpdateMaterialInstance();
	UpdateParameterCollection();
}

void AInfraredSensor::Tick(float DeltaSeconds)
{
	Super::Tick(DeltaSeconds);

	TimeSeconds += DeltaSeconds;

	EnsureRenderTarget();

	CaptureComponent->CaptureSource = CaptureSource;
	CaptureComponent->bCaptureEveryFrame = bCaptureEveryFrame;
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

	UpdateMaterialInstance();
	UpdateParameterCollection();
}

void AInfraredSensor::EnsureRenderTarget()
{
	const int32 Width = FMath::Max(1, SensorResolution.X);
	const int32 Height = FMath::Max(1, SensorResolution.Y);

	if (RenderTarget)
	{
		if (RenderTarget->SizeX != Width || RenderTarget->SizeY != Height)
		{
			RenderTarget->ResizeTarget(Width, Height);
		}
	}
	else
	{
		RenderTarget = UKismetRenderingLibrary::CreateRenderTarget2D(this, Width, Height, RTF_RGBA16f);
	}

	if (CaptureComponent->TextureTarget != RenderTarget)
	{
		CaptureComponent->TextureTarget = RenderTarget;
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

void AInfraredSensor::ApplyMaterialToCapture()
{
	CaptureComponent->PostProcessSettings.WeightedBlendables.Array.Empty();
	PostProcessMID = nullptr;

	if (PostProcessMaterial)
	{
		// A dynamic instance is needed so the runtime class lookup texture can be bound as a
		// texture parameter (a Material Parameter Collection holds no textures).
		PostProcessMID = UMaterialInstanceDynamic::Create(PostProcessMaterial.Get(), this);
		CaptureComponent->PostProcessSettings.AddBlendable(PostProcessMID, 1.0f);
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

void AInfraredSensor::UpdateMaterialInstance()
{
	if (!PostProcessMID)
	{
		return;
	}

	if (ClassLUTTexture)
	{
		PostProcessMID->SetTextureParameterValue(TEXT("ClassLUT"), ClassLUTTexture);
	}
	PostProcessMID->SetScalarParameterValue(TEXT("NumClasses"), static_cast<float>(CachedNumClasses));
}

void AInfraredSensor::UpdateParameterCollection()
{
	if (!ParameterCollection)
	{
		return;
	}

	UKismetMaterialLibrary::SetScalarParameterValue(this, ParameterCollection, TEXT("Time"), TimeSeconds);
	UKismetMaterialLibrary::SetScalarParameterValue(this, ParameterCollection, TEXT("NETD"), NETD);
	UKismetMaterialLibrary::SetScalarParameterValue(this, ParameterCollection, TEXT("PaletteIndex"), static_cast<float>(PaletteIndex));
	UKismetMaterialLibrary::SetScalarParameterValue(this, ParameterCollection, TEXT("Gain"), Gain);
	UKismetMaterialLibrary::SetScalarParameterValue(this, ParameterCollection, TEXT("Level"), Level);
	UKismetMaterialLibrary::SetScalarParameterValue(this, ParameterCollection, TEXT("ProviderMode"), static_cast<float>(static_cast<uint8>(ProviderMode)));
	UKismetMaterialLibrary::SetScalarParameterValue(this, ParameterCollection, TEXT("AmbientTemp"), AmbientTemp);
	UKismetMaterialLibrary::SetScalarParameterValue(this, ParameterCollection, TEXT("ThermalSpan"), ThermalSpan);
}
