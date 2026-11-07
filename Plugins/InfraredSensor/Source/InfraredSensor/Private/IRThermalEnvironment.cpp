#include "IRThermalEnvironment.h"
#include "InfraredScenarioTypes.h"
#include "InfraredSensorModule.h"
#include "IRContent.h"
#include "IRMath.h"

#include "Components/SceneComponent.h"
#include "Engine/DataTable.h"
#include "Engine/Texture2D.h"
#include "Engine/World.h"
#include "EngineUtils.h"
#include "Kismet/KismetMaterialLibrary.h"
#include "Materials/MaterialParameterCollection.h"
#include "Math/Float16Color.h"
#include "UObject/ConstructorHelpers.h"

AIRThermalEnvironment::AIRThermalEnvironment()
{
	PrimaryActorTick.bCanEverTick = true;

	// Before sensors, which tick in TG_PostUpdateWork, so they render with this frame's values.
	PrimaryActorTick.TickGroup = TG_PrePhysics;

	RootComponent = CreateDefaultSubobject<USceneComponent>(TEXT("Root"));

	// Plugin defaults, so a newly placed environment works without setup.
	static ConstructorHelpers::FObjectFinder<UDataTable> DefaultProfile(FIRAssetPaths::ForestScenario);
	static ConstructorHelpers::FObjectFinder<UMaterialParameterCollection> DefaultWorldParameters(FIRAssetPaths::WorldParameters);
	ScenarioProfile = DefaultProfile.Object;
	WorldParameters = DefaultWorldParameters.Object;
}

AIRThermalEnvironment* AIRThermalEnvironment::FindForWorld(const UWorld* World)
{
	if (!World)
	{
		return nullptr;
	}
	for (TActorIterator<AIRThermalEnvironment> It(const_cast<UWorld*>(World)); It; ++It)
	{
		return *It;
	}
	return nullptr;
}

void AIRThermalEnvironment::BeginPlay()
{
	Super::BeginPlay();

	int32 Count = 0;
	for (TActorIterator<AIRThermalEnvironment> It(GetWorld()); It; ++It)
	{
		++Count;
	}
	if (Count > 1)
	{
		UE_LOG(LogInfraredSensor, Warning, TEXT("%d IR Thermal Environment actors in this world; sensors use only %s."), Count, *GetNameSafe(FindForWorld(GetWorld())));
	}

	RebuildClassLUT();
	BuiltProfile = ScenarioProfile;
	UpdateWorldParameters();
}

void AIRThermalEnvironment::Tick(float DeltaSeconds)
{
	Super::Tick(DeltaSeconds);

	// Rebuild the class lookup only when the bound profile changes, not every frame.
	if (ScenarioProfile != BuiltProfile)
	{
		RebuildClassLUT();
		BuiltProfile = ScenarioProfile;
	}
	UpdateWorldParameters();
}

float AIRThermalEnvironment::GetAmbientTemp() const
{
	return FMath::Clamp(AmbientTemp, MinAmbientTempC, MaxAmbientTempC);
}

void AIRThermalEnvironment::SetAmbientTemp(float NewAmbientTempC)
{
	AmbientTemp = FIRParamRange::ClampFinite(NewAmbientTempC, MinAmbientTempC, MaxAmbientTempC, AmbientTemp);
	if (HasActorBegunPlay())
	{
		UpdateWorldParameters();
	}
}

void AIRThermalEnvironment::SetScenarioProfile(UDataTable* NewProfile)
{
	ScenarioProfile = NewProfile;
	if (HasActorBegunPlay() && ScenarioProfile != BuiltProfile)
	{
		RebuildClassLUT();
		BuiltProfile = ScenarioProfile;
	}
}

void AIRThermalEnvironment::UpdateWorldParameters()
{
	if (WorldParameters)
	{
		UKismetMaterialLibrary::SetScalarParameterValue(this, WorldParameters, FIRMaterialParams::AmbientTemp, GetAmbientTemp());
	}
}

void AIRThermalEnvironment::RebuildClassLUT()
{
	CachedNumClasses = 0;

	if (!ScenarioProfile)
	{
		ClassLUTTexture = nullptr;
		return;
	}

	TArray<FIRScenarioClassRow*> RowPtrs;
	ScenarioProfile->GetAllRows<FIRScenarioClassRow>(TEXT("AIRThermalEnvironment::RebuildClassLUT"), RowPtrs);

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
		ClassLUTTexture = nullptr;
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
