// Sequencer write-through (docs/design.md section 7.2, FR-30; carried from Phase 3). Sequencer
// sets an animated property through a function named Set<Property> when the class has one
// (FTrackInstancePropertyBindings; FPropertyRegistry::ResolveFastProperty takes the direct,
// unvalidated path only when no such function exists). These tests check that every
// animatable property of the sensor and the environment has that setter, with a parameter of
// the property's type, and that Sequencer's own binding code reaches it, so keyed values are
// clamped like any other write.

#if WITH_DEV_AUTOMATION_TESTS

#include "IRSensorComponent.h"
#include "IRSensorTypes.h"
#include "IRThermalEnvironment.h"
#include "Misc/AutomationTest.h"

#include "Engine/World.h"
#include "MovieSceneCommonHelpers.h"
#include "Tests/AutomationCommon.h"
#include "UObject/UnrealType.h"

namespace IRSequencerTests
{
/** Checks that every Interp property of Class has a Set<Property> UFUNCTION whose first parameter has the property's type. */
void ExpectSetterForEveryInterpProperty(FAutomationTestBase& Test, const UClass* Class, int32 ExpectedCount)
{
	int32 Count = 0;
	for (TFieldIterator<FProperty> It(Class, EFieldIteratorFlags::ExcludeSuper); It; ++It)
	{
		const FProperty* Property = *It;
		if (!Property->HasAnyPropertyFlags(CPF_Interp))
		{
			continue;
		}
		++Count;
		const FString SetterName = TEXT("Set") + Property->GetName();
		const UFunction* Setter = Class->FindFunctionByName(FName(*SetterName));
		if (!Test.TestNotNull(*FString::Printf(TEXT("%s.%s has a %s function"), *Class->GetName(), *Property->GetName(), *SetterName), Setter))
		{
			continue;
		}
		const FProperty* FirstParameter = nullptr;
		for (TFieldIterator<FProperty> Param(Setter); Param && (Param->PropertyFlags & CPF_Parm); ++Param)
		{
			FirstParameter = *Param;
			break;
		}
		Test.TestTrue(*FString::Printf(TEXT("%s takes the type of %s"), *SetterName, *Property->GetName()), FirstParameter && FirstParameter->SameType(Property));
	}
	Test.TestEqual(*FString::Printf(TEXT("%s animatable property count"), *Class->GetName()), Count, ExpectedCount);
}

IMPLEMENT_SIMPLE_AUTOMATION_TEST(FIRSequencerSettersTest, "InfraredSensor.Sequencer.Setters", EAutomationTestFlags::EditorContext | EAutomationTestFlags::EngineFilter)

bool FIRSequencerSettersTest::RunTest(const FString& Parameters)
{
	// Counts are the Interp properties in IRSensorComponent.h and IRThermalEnvironment.h; a new
	// animatable property must come with its setter.
	ExpectSetterForEveryInterpProperty(*this, UIRSensorComponent::StaticClass(), 9);
	ExpectSetterForEveryInterpProperty(*this, AIRThermalEnvironment::StaticClass(), 1);

	// Sequencer's binding code reaches the setters: out-of-range keyed values are clamped.
	UIRSensorComponent* Sensor = NewObject<UIRSensorComponent>();
	FTrackInstancePropertyBindings Zoom(TEXT("Zoom"), TEXT("Zoom"));
	Zoom.CallFunction<float>(*Sensor, 500.0f);
	TestEqual(TEXT("a keyed zoom of 500 is clamped to the zoom limit"), Sensor->GetZoom(), 10.0f);

	FTrackInstancePropertyBindings NETD(TEXT("NETD"), TEXT("NETD"));
	NETD.CallFunction<float>(*Sensor, 5.0f);
	TestEqual(TEXT("a keyed NETD of 5 K is clamped to 1 K"), Sensor->GetNETD(), UIRSensorComponent::MaxNETD);

	FTrackInstancePropertyBindings Supersample(TEXT("SupersampleFactor"), TEXT("SupersampleFactor"));
	Supersample.CallFunction<int32>(*Sensor, 9);
	TestEqual(TEXT("a keyed supersample factor of 9 is clamped to 4"), Sensor->GetSupersampleFactor(), UIRSensorComponent::MaxSupersampleFactor);

	// Enum tracks pass the underlying byte.
	FTrackInstancePropertyBindings Palette(TEXT("Palette"), TEXT("Palette"));
	Palette.CallFunction<uint8>(*Sensor, static_cast<uint8>(EIRPalette::BlackHot));
	TestTrue(TEXT("a keyed palette reaches SetPalette"), Sensor->GetPalette() == EIRPalette::BlackHot);

	// Actors are spawned, not constructed, and the world must have begun play: AActor::ProcessEvent
	// runs functions on an actor only once its world's actors are initialized, so before that
	// Sequencer's setter call (through ProcessEvent) does nothing. In play, actors are initialized.
	FTestWorldWrapper Wrapper;
	if (!TestTrue(TEXT("test world begins play"), Wrapper.CreateTestWorld(EWorldType::Game) && Wrapper.BeginPlayInTestWorld()))
	{
		Wrapper.ForwardErrorMessages(this);
		return false;
	}
	AIRThermalEnvironment* Environment = Wrapper.GetTestWorld()->SpawnActor<AIRThermalEnvironment>();
	if (!TestNotNull(TEXT("environment spawns"), Environment))
	{
		return false;
	}
	FTrackInstancePropertyBindings Ambient(TEXT("AmbientTemp"), TEXT("AmbientTemp"));
	Ambient.CallFunction<float>(*Environment, 200.0f);
	TestEqual(TEXT("a keyed ambient of 200 C is clamped to 60 C"), Environment->GetAmbientTemp(), AIRThermalEnvironment::MaxAmbientTempC);
	return true;
}
} // namespace IRSequencerTests

#endif // WITH_DEV_AUTOMATION_TESTS
