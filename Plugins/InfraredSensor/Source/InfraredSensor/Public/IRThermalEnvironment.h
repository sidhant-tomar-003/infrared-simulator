#pragma once

#include "CoreMinimal.h"
#include "GameFramework/Actor.h"
#include "IRThermalEnvironment.generated.h"

class UDataTable;
class UMaterialParameterCollection;
class UTexture2D;

/**
 * World conditions shared by every sensor (docs/design.md section 7.1, FR-4, FR-28). Place one
 * per level. It writes the world parameters to MPC_IRWorld and builds the class lookup texture
 * from the scenario profile once for all sensors (section 3.2). Without one, sensors fall back
 * to scene luminance and the collection's stored ambient value. Time of day, sun, cloud, and
 * atmosphere join in Phase 7.
 */
UCLASS(meta = (DisplayName = "IR Thermal Environment"))
class INFRAREDSENSOR_API AIRThermalEnvironment : public AActor
{
	GENERATED_BODY()

public:
	AIRThermalEnvironment();

	virtual void BeginPlay() override;
	virtual void Tick(float DeltaSeconds) override;

	/** Ambient temperature limits in degrees Celsius. */
	static constexpr float MinAmbientTempC = -50.0f;
	static constexpr float MaxAmbientTempC = 60.0f;

	/** The environment sensors in this world use: the first one found. Null when there is none. */
	static AIRThermalEnvironment* FindForWorld(const UWorld* World);

	/** Ambient temperature in degrees Celsius, clamped to its range. */
	UFUNCTION(BlueprintPure, Category = "IR Environment")
	float GetAmbientTemp() const;

	/**
	 * Sets the ambient temperature, clamped to [MinAmbientTempC, MaxAmbientTempC]; non-finite
	 * input is ignored. During play it reaches the world parameters at once, so the next sensor
	 * frame uses it.
	 */
	UFUNCTION(BlueprintCallable, Category = "IR Environment")
	void SetAmbientTemp(float NewAmbientTempC);

	/** Binds a scenario profile (null for none). During play the class lookup rebuilds at once. */
	UFUNCTION(BlueprintCallable, Category = "IR Environment")
	void SetScenarioProfile(UDataTable* NewProfile);

	UFUNCTION(BlueprintPure, Category = "IR Environment")
	UDataTable* GetScenarioProfile() const
	{
		return ScenarioProfile;
	}

	/** Per-class lookup texture built from the scenario profile; null when no profile is bound. */
	UTexture2D* GetClassLUT() const
	{
		return ClassLUTTexture;
	}

	/** Width of the class lookup texture; 0 when no profile is bound. */
	int32 GetNumClasses() const
	{
		return CachedNumClasses;
	}

protected:
	/**
	 * Ambient temperature baseline in degrees Celsius. Class temperatures are offsets from it,
	 * and the radiometric output adds it back (docs/design.md section 3.1).
	 */
	UPROPERTY(EditAnywhere, BlueprintReadWrite, BlueprintSetter = SetAmbientTemp, Interp, Category = "IR Environment", meta = (ClampMin = "-50.0", ClampMax = "60.0"))
	float AmbientTemp = 15.0f;

	/** Scenario profile: a DataTable of FIRScenarioClassRow feeding the stencil-class lookup. Default: forest. */
	UPROPERTY(EditAnywhere, BlueprintReadWrite, BlueprintSetter = SetScenarioProfile, Category = "IR Environment")
	TObjectPtr<UDataTable> ScenarioProfile;

	/** World Material Parameter Collection (MPC_IRWorld). Stage 2 reads AmbientTemp from it. */
	UPROPERTY(EditAnywhere, BlueprintReadOnly, Category = "IR Environment")
	TObjectPtr<UMaterialParameterCollection> WorldParameters;

private:
	/** Runtime per-class lookup texture. Not a committed asset. */
	UPROPERTY(Transient)
	TObjectPtr<UTexture2D> ClassLUTTexture;

	/** Profile the current lookup texture was built from, so it rebuilds only when the profile changes. */
	UPROPERTY(Transient)
	TObjectPtr<UDataTable> BuiltProfile;

	int32 CachedNumClasses = 0;

	void RebuildClassLUT();
	void UpdateWorldParameters();
};
