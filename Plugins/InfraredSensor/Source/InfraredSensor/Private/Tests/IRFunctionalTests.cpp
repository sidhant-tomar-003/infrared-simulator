// GPU functional tests (docs/design.md section 14, Phase 4 checkpoint 3). Each test builds a
// small scene in a transient game world from C++, renders sensor frames on demand
// (UIRSensorComponent::RenderFrameNow), reads the targets back, and compares them with the C++
// mirrors of the shaders in IRMath.h. The world is not ticked, so nothing renders between the
// explicit frames and every frame index is chosen by the test. The exception is the
// determinism test (Phase 5), which ticks the world so the recorder drives the frames.

#if WITH_DEV_AUTOMATION_TESTS

#include "InfraredScenarioTypes.h"
#include "InfraredSensorActor.h"
#include "IRDiskSink.h"
#include "IRFixedStepTimeStep.h"
#include "IRMath.h"
#include "IRRecordingFormat.h"
#include "IRRecordingSubsystem.h"
#include "IRSensorComponent.h"
#include "IRThermalEnvironment.h"
#include "Misc/AutomationTest.h"

#include "AssetCompilingManager.h"
#include "Components/StaticMeshComponent.h"
#include "Engine/DataTable.h"
#include "Engine/StaticMesh.h"
#include "Engine/StaticMeshActor.h"
#include "Engine/TextureRenderTarget2D.h"
#include "Engine/World.h"
#include "Dom/JsonObject.h"
#include "HAL/FileManager.h"
#include "HAL/IConsoleManager.h"
#include "IImageWrapperModule.h"
#include "ImageCore.h"
#include "Math/Float16.h"
#include "Misc/FileHelper.h"
#include "Misc/Paths.h"
#include "Modules/ModuleManager.h"
#include "Serialization/JsonReader.h"
#include "Serialization/JsonSerializer.h"
#include "RenderingThread.h"
#include "Tests/AutomationCommon.h"
#include "TextureResource.h"
#include "UObject/Package.h"

namespace IRFunctionalTest
{
/** Detector format of the test sensors. Even on both axes, so the image centre is a pixel boundary at every k. */
const FIntPoint Detector(64, 48);

/** Distance from the sensor to a panel's front face, in centimetres. */
constexpr float PanelDistanceCm = 1000.0f;

/** Half the side of a full panel, in centimetres: covers a 90 degree view at PanelDistanceCm with margin. */
constexpr float PanelHalfSizeCm = 4000.0f;

/**
 * Range tolerance (NFR-2): a fraction of the range, or RangeFloorMeters where that is larger
 * (docs/design.md section 3.1). The signal target is 32-bit float, so what remains is the
 * 32-bit arithmetic of the depth buffer, the engine's depth decode, and the slant-range
 * formula, measured at up to 2.6e-6 of the range from 600 m to 50 km, and a depth about
 * 0.8 mm short at 10 to 600 m (cause not identified; up to 1.2 mm of range at the corners of a
 * 90 degree view). The tests log the mean ratio and the largest relative error.
 */
constexpr float RangeTolerance = 1.0e-5f;
constexpr float RangeFloorMeters = 0.002f;

/** Field of view of the test sensors, in degrees. */
constexpr float FieldOfViewDeg = 90.0f;

/**
 * Ambient temperature of the test world, in degrees Celsius. Not the collection's stored
 * default, so an ambient value that never reaches the shader shows up as a wrong temperature.
 */
constexpr float AmbientC = 21.5f;

/** Kelvin at 0 degrees Celsius, added in the same order as in IRSensor.ush. */
constexpr float AmbientK = AmbientC + 273.15f;

/** Display mapping of the test sensors (the component defaults). */
constexpr float ThermalSpan = 60.0f;
constexpr float Gain = 1.0f;
constexpr float Level = 0.0f;

/**
 * Test profile: one class per stencil value 0 to 7. The offsets fall in different 16-bit float
 * bands (docs/design.md section 3.1) and are distinct, so a lookup off by one class shows.
 */
struct FClass
{
	int32 Stencil;
	float DeltaT;
};

const FClass Classes[] = {
	{ 0, 6.0f }, // background
	{ 1, 0.1f },
	{ 2, 9.3f },  // 8 to 16 K band
	{ 3, 20.7f }, // 16 to 32 K
	{ 4, 40.1f }, // 32 to 64 K
	{ 5, -3.3f },
	{ 6, 300.3f }, // 256 to 512 K (fires)
	{ 7, 80.0f },
};

/** Class used for panels in the integration and noise tests. */
constexpr int32 PanelClass = 2;

float ClassDeltaT(int32 ClassId)
{
	for (const FClass& Class : Classes)
	{
		if (Class.Stencil == ClassId)
		{
			return Class.DeltaT;
		}
	}
	return 0.0f;
}

/** A value as a 16-bit float holds it: the class lookup is 16-bit float, so the signal carries offsets at that precision. */
float Half(float Value)
{
	return FFloat16(Value).GetFloat();
}

/** Offset of a class as the shader sees it. */
float ClassOffset(int32 ClassId)
{
	return Half(ClassDeltaT(ClassId));
}

/** Spacing between neighbouring 16-bit float values at Value (normal range). */
float HalfSpacing(float Value)
{
	const int32 Exponent = FMath::FloorToInt(FMath::Log2(FMath::Abs(Value)));
	return FMath::Pow(2.0f, static_cast<float>(Exponent - 10));
}

/**
 * Class of a pixel in the quadrant scene: the panel covers the top-right quarter of the view
 * (+Y is right and +Z is up in the sensor's view), the rest is empty background.
 */
int32 QuadrantClass(int32 X, int32 Y, const FIntPoint& Size)
{
	return (X >= Size.X / 2 && Y < Size.Y / 2) ? PanelClass : 0;
}

/** One sensor frame read back from the GPU. */
struct FFrame
{
	FIntPoint SignalSize = FIntPoint::ZeroValue;
	FIntPoint DetectorSize = FIntPoint::ZeroValue;
	TArray<FLinearColor> Signal;
	TArray<FLinearColor> Radiometric;
	TArray<FLinearColor> Display;

	const FLinearColor& SignalAt(int32 X, int32 Y) const
	{
		return Signal[Y * SignalSize.X + X];
	}

	const FLinearColor& RadiometricAt(int32 X, int32 Y) const
	{
		return Radiometric[Y * DetectorSize.X + X];
	}

	const FLinearColor& DisplayAt(int32 X, int32 Y) const
	{
		return Display[Y * DetectorSize.X + X];
	}
};

/** Reads a render target as linear floats, unscaled (RCM_MinMax). Blocks until the GPU is done. */
bool ReadTarget(UTextureRenderTarget2D* Target, FIntPoint& OutSize, TArray<FLinearColor>& OutPixels)
{
	FTextureRenderTargetResource* Resource = Target ? Target->GameThread_GetRenderTargetResource() : nullptr;
	if (!Resource)
	{
		return false;
	}
	OutSize = FIntPoint(Target->SizeX, Target->SizeY);
	return Resource->ReadLinearColorPixels(OutPixels, FReadSurfaceDataFlags(RCM_MinMax, CubeFace_MAX)) && OutPixels.Num() == OutSize.X * OutSize.Y;
}

/**
 * Checks Predicate(X, Y, Detail) for every pixel of a Size image. Reports the first few
 * failures with the predicate's detail and then the count, so a broken frame does not produce
 * thousands of errors.
 */
template <typename PredicateType>
bool ExpectEvery(FAutomationTestBase& Test, const FString& What, const FIntPoint& Size, PredicateType Predicate)
{
	constexpr int32 MaxReported = 5;
	int32 Failures = 0;
	for (int32 Y = 0; Y < Size.Y; ++Y)
	{
		for (int32 X = 0; X < Size.X; ++X)
		{
			FString Detail;
			if (!Predicate(X, Y, Detail))
			{
				if (Failures < MaxReported)
				{
					Test.AddError(FString::Printf(TEXT("%s, pixel (%d, %d): %s"), *What, X, Y, *Detail));
				}
				++Failures;
			}
		}
	}
	if (Failures > MaxReported)
	{
		Test.AddError(FString::Printf(TEXT("%s: %d of %d pixels fail."), *What, Failures, Size.X * Size.Y));
	}
	return Failures == 0;
}

/** Fraction of detectors whose radiometric temperature differs between two frames. */
float FractionChanged(const FFrame& A, const FFrame& B)
{
	if (A.Radiometric.Num() == 0 || A.Radiometric.Num() != B.Radiometric.Num())
	{
		return 0.0f;
	}
	int32 Changed = 0;
	for (int32 Index = 0; Index < A.Radiometric.Num(); ++Index)
	{
		Changed += (A.Radiometric[Index].R != B.Radiometric[Index].R) ? 1 : 0;
	}
	return static_cast<float>(Changed) / static_cast<float>(A.Radiometric.Num());
}

/** Whether two frames are identical in every channel of every target. */
bool Identical(const FFrame& A, const FFrame& B)
{
	return A.SignalSize == B.SignalSize && A.Signal == B.Signal && A.Radiometric == B.Radiometric && A.Display == B.Display;
}

/** Tangents of half the horizontal and vertical field of view, as the sensor passes them to M_IRSignal. */
FVector2f TanHalfFovOf(const UIRSensorComponent* Sensor, const FIntPoint& DetectorSize)
{
	const float TanX = FMath::Tan(FMath::DegreesToRadians(0.5f * Sensor->GetEffectiveFOV()));
	return FVector2f(TanX, TanX * static_cast<float>(DetectorSize.Y) / static_cast<float>(DetectorSize.X));
}

/**
 * Checks every signal pixel's range for a panel perpendicular to the view axis at DistanceCm,
 * whose depth is the same everywhere, against FIRGeometry::SlantRangeMeters at the pixel centre,
 * within RangeTolerance of the range or RangeFloorMeters, whichever is larger. Logs the mean ratio of measured to expected range and the
 * largest relative error.
 */
void ExpectRange(FAutomationTestBase& Test, const FString& What, const FFrame& Frame, float DistanceCm, const FVector2f& TanHalfFov)
{
	double RatioSum = 0.0;
	double MaxRelativeError = 0.0;
	const auto RangeMatches = [&](int32 X, int32 Y, FString& Detail)
	{
		const FVector2f Ndc(
			(static_cast<float>(X) + 0.5f) / static_cast<float>(Frame.SignalSize.X) * 2.0f - 1.0f,
			(static_cast<float>(Y) + 0.5f) / static_cast<float>(Frame.SignalSize.Y) * 2.0f - 1.0f);
		const float Expected = FIRGeometry::SlantRangeMeters(DistanceCm, Ndc, TanHalfFov);
		const float Measured = Frame.SignalAt(X, Y).B;
		RatioSum += static_cast<double>(Measured) / static_cast<double>(Expected);
		MaxRelativeError = FMath::Max(MaxRelativeError, FMath::Abs(static_cast<double>(Measured) - static_cast<double>(Expected)) / static_cast<double>(Expected));
		const float Tolerance = FMath::Max(RangeTolerance * Expected, RangeFloorMeters);
		if (FMath::Abs(Measured - Expected) <= Tolerance)
		{
			return true;
		}
		Detail = FString::Printf(TEXT("%.4f m; expected %.4f m (within %.4f m)"), Measured, Expected, Tolerance);
		return false;
	};
	ExpectEvery(Test, What, Frame.SignalSize, RangeMatches);
	Test.AddInfo(FString::Printf(TEXT("%s: mean measured / expected range %.9f, largest relative error %.3e"), *What, RatioSum / static_cast<double>(Frame.SignalSize.X * Frame.SignalSize.Y), MaxRelativeError));
}

/**
 * A transient game world with an IR environment (the test profile, AmbientC), panels, and
 * sensors. Destroyed with the object.
 */
class FTestScene
{
public:
	explicit FTestScene(FAutomationTestBase& InTest)
		: Test(InTest)
	{
	}

	/** Creates the world, begins play, and spawns the environment. False when the scene cannot be built. */
	bool Begin()
	{
		// The stencil provider needs the custom depth pass with stencil (docs/asset-reference.md section 6).
		const IConsoleVariable* CustomDepth = IConsoleManager::Get().FindConsoleVariable(TEXT("r.CustomDepth"));
		if (!Test.TestTrue(TEXT("r.CustomDepth is 3 (custom depth with stencil)"), CustomDepth && CustomDepth->GetInt() == 3))
		{
			return false;
		}

		if (!Wrapper.CreateTestWorld(EWorldType::Game) || !Wrapper.BeginPlayInTestWorld())
		{
			Wrapper.ForwardErrorMessages(&Test);
			return false;
		}
		World = Wrapper.GetTestWorld();

		Cube = LoadObject<UStaticMesh>(nullptr, TEXT("/Engine/BasicShapes/Cube.Cube"));
		if (!Test.TestNotNull(TEXT("engine cube mesh loads"), Cube.Get()))
		{
			return false;
		}

		// Configured before its BeginPlay, which builds the class lookup and writes the world parameters.
		Environment = World->SpawnActorDeferred<AIRThermalEnvironment>(AIRThermalEnvironment::StaticClass(), FTransform::Identity);
		if (!Test.TestNotNull(TEXT("environment spawns"), Environment))
		{
			return false;
		}
		Environment->SetScenarioProfile(MakeProfile(World));
		Environment->SetAmbientTemp(AmbientC);
		Environment->FinishSpawning(FTransform::Identity);
		return true;
	}

	AIRThermalEnvironment* GetEnvironment() const
	{
		return Environment;
	}

	/**
	 * Adds a panel facing the sensors at PanelDistanceCm (PanelTransform), tagged with Stencil.
	 */
	UStaticMeshComponent* AddPanel(float Direction, const FVector2D& MinYZ, const FVector2D& MaxYZ, int32 Stencil)
	{
		const FTransform Transform = PanelTransform(Direction, PanelDistanceCm, MinYZ, MaxYZ);

		AStaticMeshActor* Actor = World->SpawnActorDeferred<AStaticMeshActor>(AStaticMeshActor::StaticClass(), Transform);
		if (!Test.TestNotNull(TEXT("panel spawns"), Actor))
		{
			return nullptr;
		}
		UStaticMeshComponent* Mesh = Actor->GetStaticMeshComponent();
		Mesh->SetMobility(EComponentMobility::Movable); // so the stencil value can change during play
		Mesh->SetStaticMesh(Cube.Get());
		Mesh->SetRenderCustomDepth(true);
		Mesh->SetCustomDepthStencilValue(Stencil);
		Actor->FinishSpawning(Transform);
		return Mesh;
	}

	/** A panel that fills the whole view of a sensor at the origin. */
	UStaticMeshComponent* AddFullPanel(float Direction, int32 Stencil)
	{
		return AddPanel(Direction, FVector2D(-PanelHalfSizeCm, -PanelHalfSizeCm), FVector2D(PanelHalfSizeCm, PanelHalfSizeCm), Stencil);
	}

	/**
	 * Moves a full panel along +X to DistanceCm, enlarged with distance so it still fills a view
	 * up to about 22 degrees wide beyond PanelDistanceCm.
	 */
	static void MoveFullPanel(UStaticMeshComponent* Panel, float DistanceCm)
	{
		const double HalfSize = FMath::Max(static_cast<double>(PanelHalfSizeCm), 0.2 * DistanceCm);
		Panel->SetWorldTransform(PanelTransform(1.0f, DistanceCm, FVector2D(-HalfSize, -HalfSize), FVector2D(HalfSize, HalfSize)));
	}

	/**
	 * A panel with one corner on the view axis that fills the top-right quarter of the view of a
	 * sensor at the origin looking along +X (QuadrantClass). Its edges project exactly onto the
	 * image centre lines, which are pixel and detector boundaries at every k.
	 */
	UStaticMeshComponent* AddQuadrantPanel(int32 Stencil)
	{
		return AddPanel(1.0f, FVector2D(0.0, 0.0), FVector2D(PanelHalfSizeCm, PanelHalfSizeCm), Stencil);
	}

	/** Adds a sensor at the origin looking along +X (Yaw 0) or -X (Yaw 180), and renders one warm-up frame. */
	UIRSensorComponent* AddSensor(float Yaw, const FIntPoint& DetectorSize, int32 SupersampleFactor, float NETD, int32 NoiseSeed)
	{
		AInfraredSensor* Actor = World->SpawnActor<AInfraredSensor>(FVector::ZeroVector, FRotator(0.0f, Yaw, 0.0f));
		UIRSensorComponent* Sensor = Actor ? Actor->GetSensorComponent() : nullptr;
		if (!Test.TestNotNull(TEXT("sensor spawns"), Sensor))
		{
			return nullptr;
		}
		Sensor->SetSensorResolution(DetectorSize);
		Sensor->SetSupersampleFactor(SupersampleFactor);
		Sensor->SetNETD(NETD);
		Sensor->SetNoiseSeed(NoiseSeed);
		Sensor->SetBaseFOV(FieldOfViewDeg);
		Sensor->SetZoom(1.0f);
		Sensor->SetThermalSpan(ThermalSpan);
		Sensor->SetGain(Gain);
		Sensor->SetLevel(Level);
		Sensor->SetPalette(EIRPalette::WhiteHot);

		// A material still compiling renders as the engine's default material, so wait for
		// shaders (and meshes) before any frame a test reads, and render one frame to create the
		// capture's view state.
		FAssetCompilingManager::Get().FinishAllCompilation();
		if (!Test.TestTrue(TEXT("warm-up frame renders"), Sensor->RenderFrameNow(0)))
		{
			return nullptr;
		}
		FlushRenderingCommands();
		return Sensor;
	}

	/** Queues one frame on Sensor without reading it back. */
	bool RenderOnly(UIRSensorComponent* Sensor, int64 FrameIndex)
	{
		FAssetCompilingManager::Get().FinishAllCompilation();
		return Test.TestTrue(*FString::Printf(TEXT("frame %lld renders"), FrameIndex), Sensor->RenderFrameNow(FrameIndex));
	}

	/** Reads all three of Sensor's targets back. */
	bool Read(UIRSensorComponent* Sensor, FFrame& Out)
	{
		FIntPoint DisplaySize;
		const bool bRead = ReadTarget(Sensor->GetSignalTarget(), Out.SignalSize, Out.Signal) && ReadTarget(Sensor->GetRadiometricTarget(), Out.DetectorSize, Out.Radiometric) && ReadTarget(Sensor->GetDisplayTarget(), DisplaySize, Out.Display);
		return Test.TestTrue(TEXT("targets read back"), bRead && DisplaySize == Out.DetectorSize);
	}

	/** Renders FrameIndex on Sensor and reads it back. */
	bool Render(UIRSensorComponent* Sensor, int64 FrameIndex, FFrame& Out)
	{
		return RenderOnly(Sensor, FrameIndex) && Read(Sensor, Out);
	}

	/** Ticks the world once, like one engine frame: pre-actor-tick delegates, components, and tickable objects. */
	bool Tick(float DeltaSeconds)
	{
		if (Wrapper.TickTestWorld(DeltaSeconds))
		{
			return true;
		}
		Wrapper.ForwardErrorMessages(&Test);
		return false;
	}

	UWorld* GetWorld() const
	{
		return World;
	}

private:
	FAutomationTestBase& Test;
	FTestWorldWrapper Wrapper;
	UWorld* World = nullptr;
	TObjectPtr<UStaticMesh> Cube;
	AIRThermalEnvironment* Environment = nullptr;

	/**
	 * Transform of a 10 cm thick panel whose front face lies DistanceCm from the origin along +X
	 * (Direction 1) or -X (Direction -1), spanning [MinYZ, MaxYZ] in Y and Z. The engine cube is
	 * 100 cm with its pivot at the centre.
	 */
	static FTransform PanelTransform(float Direction, double DistanceCm, const FVector2D& MinYZ, const FVector2D& MaxYZ)
	{
		constexpr double ThicknessCm = 10.0;
		const FVector Centre(Direction * (DistanceCm + 0.5 * ThicknessCm), 0.5 * (MinYZ.X + MaxYZ.X), 0.5 * (MinYZ.Y + MaxYZ.Y));
		const FVector Scale(ThicknessCm / 100.0, (MaxYZ.X - MinYZ.X) / 100.0, (MaxYZ.Y - MinYZ.Y) / 100.0);
		return FTransform(FQuat::Identity, Centre, Scale);
	}

	/**
	 * The test profile, owned by the scene's world under a fixed name. Recordings write the
	 * profile's name (frames.csv, manifest), so a generated name such as DataTable_12 would
	 * differ between otherwise identical runs.
	 */
	static UDataTable* MakeProfile(UWorld* Outer)
	{
		UDataTable* Table = NewObject<UDataTable>(Outer, TEXT("DT_IRTestProfile"));
		Table->RowStruct = FIRScenarioClassRow::StaticStruct();
		for (const FClass& Class : Classes)
		{
			FIRScenarioClassRow Row;
			Row.Stencil = Class.Stencil;
			Row.ClassName = FName(*FString::Printf(TEXT("TestClass%d"), Class.Stencil));
			Row.DeltaTFromAmbient = Class.DeltaT;
			Row.Emissivity = 1.0f;
			Table->AddRow(FName(*FString::Printf(TEXT("Class%d"), Class.Stencil)), Row);
		}
		return Table;
	}
};

/** Checks every detector of a frame of a uniform class with no noise. */
void ExpectUniformClass(FAutomationTestBase& Test, const FString& What, const FFrame& Frame, int32 ClassId, float AmbientKelvin)
{
	const float Offset = ClassOffset(ClassId);
	const float Expected = AmbientKelvin + Offset;
	const auto UniformMatches = [&](int32 X, int32 Y, FString& Detail)
	{
		const FLinearColor& P = Frame.RadiometricAt(X, Y);
		if (FMath::IsNearlyEqual(P.R, Expected, 1.0e-4f) && P.G == static_cast<float>(ClassId))
		{
			return true;
		}
		Detail = FString::Printf(TEXT("%.5f K, class %.2f; expected %.5f K, class %d"), P.R, P.G, Expected, ClassId);
		return false;
	};
	ExpectEvery(Test, What + TEXT(", radiometric"), Frame.DetectorSize, UniformMatches);
}

// The tests are inside the namespace too: a file-scope using-directive would leak into the other
// files of a unity build.

IMPLEMENT_SIMPLE_AUTOMATION_TEST(FIRFunctionalClassMappingTest, "InfraredSensor.Functional.ClassMapping", EAutomationTestFlags::EditorContext | EAutomationTestFlags::NonNullRHI | EAutomationTestFlags::EngineFilter)

bool FIRFunctionalClassMappingTest::RunTest(const FString& Parameters)
{
	// Each stencil value maps to its class's offset (as the 16-bit class lookup holds it) and
	// ID in the signal, to ambient plus that offset in the radiometric output, and to the
	// display mapping of IRMath.h in the display output.
	FTestScene Scene(*this);
	if (!Scene.Begin())
	{
		return false;
	}
	UStaticMeshComponent* Panel = Scene.AddFullPanel(1.0f, 0);
	UIRSensorComponent* Sensor = Scene.AddSensor(0.0f, Detector, 1, 0.0f, 0);
	if (!Panel || !Sensor)
	{
		return false;
	}

	auto CheckStencil = [&](int32 Stencil, int32 ExpectedClass, EIRPalette Palette)
	{
		Panel->SetCustomDepthStencilValue(Stencil);
		Sensor->SetPalette(Palette);
		FFrame Frame;
		if (!Scene.Render(Sensor, 1, Frame))
		{
			return;
		}
		const FString Label = FString::Printf(TEXT("stencil %d"), Stencil);
		const float Offset = ClassOffset(ExpectedClass);

		const auto SignalMatches = [&](int32 X, int32 Y, FString& Detail)
		{
			const FLinearColor& P = Frame.SignalAt(X, Y);
			if (P.R == Offset && P.G == static_cast<float>(ExpectedClass))
			{
				return true;
			}
			Detail = FString::Printf(TEXT("offset %.6f K, class %.2f; expected %.6f K (%.4f K as a 16-bit float), class %d"), P.R, P.G, Offset, ClassDeltaT(ExpectedClass), ExpectedClass);
			return false;
		};
		ExpectEvery(*this, Label + TEXT(", signal"), Frame.SignalSize, SignalMatches);

		ExpectUniformClass(*this, Label, Frame, ExpectedClass, AmbientK);

		const float ExpectedDisplay = FIRDisplay::DisplayValue(Offset, ThermalSpan, Gain, Level, static_cast<int32>(Palette));
		const auto DisplayMatches = [&](int32 X, int32 Y, FString& Detail)
		{
			const FLinearColor& P = Frame.DisplayAt(X, Y);
			if (FMath::IsNearlyEqual(P.R, ExpectedDisplay, 1.0e-3f))
			{
				return true;
			}
			Detail = FString::Printf(TEXT("display %.5f; expected %.5f"), P.R, ExpectedDisplay);
			return false;
		};
		ExpectEvery(*this, Label + TEXT(", display"), Frame.DetectorSize, DisplayMatches);
	};

	for (const FClass& Class : Classes)
	{
		CheckStencil(Class.Stencil, Class.Stencil, EIRPalette::WhiteHot);
	}

	// A stencil value the profile has no row for reads as class 0 (IRSignal.ush).
	CheckStencil(20, 0, EIRPalette::WhiteHot);

	// The palette reaches the display output.
	CheckStencil(PanelClass, PanelClass, EIRPalette::BlackHot);

	// Precision (docs/design.md section 3.1). The signal holds exactly the 16-bit float of
	// each offset, as the class lookup stores it (checked above), which is within half the
	// documented spacing of its band.
	struct FBand
	{
		float DeltaT;
		float Spacing;
	};
	const FBand Bands[] = { { 9.3f, 0.0078125f }, { 20.7f, 0.015625f }, { 40.1f, 0.03125f }, { 300.3f, 0.25f } };
	for (const FBand& Band : Bands)
	{
		TestTrue(*FString::Printf(TEXT("%.1f K is held within %.4f K (half the documented spacing)"), Band.DeltaT, 0.5f * Band.Spacing), FMath::Abs(Half(Band.DeltaT) - Band.DeltaT) <= 0.5f * Band.Spacing);
		TestEqual(*FString::Printf(TEXT("spacing at %.1f K is the documented %.4f K"), Band.DeltaT, Band.Spacing), HalfSpacing(Band.DeltaT), Band.Spacing);
	}
	return true;
}

IMPLEMENT_SIMPLE_AUTOMATION_TEST(FIRFunctionalMeanUnderKTest, "InfraredSensor.Functional.MeanUnderK", EAutomationTestFlags::EditorContext | EAutomationTestFlags::NonNullRHI | EAutomationTestFlags::EngineFilter)

bool FIRFunctionalMeanUnderKTest::RunTest(const FString& Parameters)
{
	// Detector integration (docs/design.md section 4.1, FR-5). A panel covers the top-right
	// quarter of the view, with edges on detector boundaries. At every k each detector covers
	// one surface only, so its temperature, and the image mean, must not change with k; the
	// labels come from the block centre (FIRSampling::CenterSample).
	FTestScene Scene(*this);
	if (!Scene.Begin())
	{
		return false;
	}
	UStaticMeshComponent* Panel = Scene.AddQuadrantPanel(PanelClass);
	UIRSensorComponent* Sensor = Scene.AddSensor(0.0f, Detector, 1, 0.0f, 0);
	if (!Panel || !Sensor)
	{
		return false;
	}

	// A quarter of the detectors see the panel, the rest the background.
	const double ExpectedMean = AmbientK + 0.25 * ClassOffset(PanelClass) + 0.75 * ClassOffset(0);

	for (int32 K = 1; K <= 4; ++K)
	{
		Sensor->SetSupersampleFactor(K);
		FFrame Frame;
		if (!Scene.Render(Sensor, 1, Frame))
		{
			return false;
		}
		const FString Label = FString::Printf(TEXT("k = %d"), K);
		TestEqual(*(Label + TEXT(": signal size is k times the detector")), Frame.SignalSize, Detector * K);
		TestEqual(*(Label + TEXT(": detector size")), Frame.DetectorSize, Detector);

		const auto SignalMatches = [&](int32 X, int32 Y, FString& Detail)
		{
			const int32 ClassId = QuadrantClass(X, Y, Frame.SignalSize);
			const FLinearColor& P = Frame.SignalAt(X, Y);
			if (P.G == static_cast<float>(ClassId) && P.R == ClassOffset(ClassId))
			{
				return true;
			}
			Detail = FString::Printf(TEXT("class %.2f, offset %.5f K; expected class %d, %.5f K"), P.G, P.R, ClassId, ClassOffset(ClassId));
			return false;
		};
		ExpectEvery(*this, Label + TEXT(", signal (panel expected top right: +Y right, +Z up)"), Frame.SignalSize, SignalMatches);

		double Sum = 0.0;
		const auto RadiometricMatches = [&](int32 X, int32 Y, FString& Detail)
		{
			const int32 ClassId = QuadrantClass(X, Y, Frame.DetectorSize);
			const float Expected = AmbientK + ClassOffset(ClassId);
			const FIntPoint Centre = FIRSampling::CenterSample(FIntPoint(X, Y), K);
			const FLinearColor& P = Frame.RadiometricAt(X, Y);
			const FLinearColor& CentreSignal = Frame.SignalAt(Centre.X, Centre.Y);
			Sum += P.R;
			if (FMath::IsNearlyEqual(P.R, Expected, 1.0e-4f) && P.G == static_cast<float>(ClassId) && P.G == CentreSignal.G && P.B == CentreSignal.B)
			{
				return true;
			}
			Detail = FString::Printf(TEXT("%.5f K, class %.2f, range %.3f m; expected %.5f K, class %d, range %.3f m (block centre %d, %d)"), P.R, P.G, P.B, Expected, ClassId, CentreSignal.B, Centre.X, Centre.Y);
			return false;
		};
		ExpectEvery(*this, Label + TEXT(", radiometric"), Frame.DetectorSize, RadiometricMatches);

		const double Mean = Sum / static_cast<double>(Frame.DetectorSize.X * Frame.DetectorSize.Y);
		TestEqual(*(Label + TEXT(": image mean")), Mean, ExpectedMean, 1.0e-4);
	}
	return true;
}

IMPLEMENT_SIMPLE_AUTOMATION_TEST(FIRFunctionalNoiseTest, "InfraredSensor.Functional.Noise", EAutomationTestFlags::EditorContext | EAutomationTestFlags::NonNullRHI | EAutomationTestFlags::EngineFilter)

bool FIRFunctionalNoiseTest::RunTest(const FString& Parameters)
{
	// Temporal noise and determinism (docs/design.md sections 4.3 and 5.3, NFR-6, NFR-7). The
	// same frame index and seed give identical frames, edges included; another frame or seed
	// gives different noise; and the GPU noise equals FIRNoise in IRMath.h for every detector
	// (CPU and GPU parity of IRCommon.ush).
	constexpr float NETD = 0.5f;
	constexpr int32 Seed = 4321;
	constexpr int64 Frame = 7;
	constexpr int32 K = 2; // the noise is indexed by detector, not by render pixel

	FTestScene Scene(*this);
	if (!Scene.Begin())
	{
		return false;
	}
	UStaticMeshComponent* Panel = Scene.AddQuadrantPanel(PanelClass);
	UIRSensorComponent* Sensor = Scene.AddSensor(0.0f, Detector, K, NETD, Seed);
	if (!Panel || !Sensor)
	{
		return false;
	}

	FFrame First;
	FFrame Again;
	if (!Scene.Render(Sensor, Frame, First) || !Scene.Render(Sensor, Frame, Again))
	{
		return false;
	}
	TestTrue(TEXT("the same frame index and seed render identically, in every target"), Identical(First, Again));

	double NoiseSum = 0.0;
	double NoiseSquares = 0.0;
	const auto NoiseMatches = [&](int32 X, int32 Y, FString& Detail)
	{
		const int32 ClassId = QuadrantClass(X, Y, First.DetectorSize);
		const float Gaussian = FIRNoise::DetectorGaussian(static_cast<uint32>(X), static_cast<uint32>(Y), static_cast<uint32>(Frame), static_cast<uint32>(Seed));
		const float Expected = AmbientK + (ClassOffset(ClassId) + NETD * Gaussian);
		const float Measured = First.RadiometricAt(X, Y).R;
		const double Noise = static_cast<double>(Measured) - (AmbientK + ClassOffset(ClassId));
		NoiseSum += Noise;
		NoiseSquares += Noise * Noise;
		if (FMath::IsNearlyEqual(Measured, Expected, 1.0e-3f))
		{
			return true;
		}
		Detail = FString::Printf(TEXT("GPU %.5f K, CPU %.5f K (Gaussian %.5f)"), Measured, Expected, Gaussian);
		return false;
	};
	ExpectEvery(*this, TEXT("CPU and GPU noise parity"), First.DetectorSize, NoiseMatches);

	const int32 Count = First.DetectorSize.X * First.DetectorSize.Y;
	const double Mean = NoiseSum / Count;
	const double StdDev = FMath::Sqrt(FMath::Max(0.0, NoiseSquares / Count - Mean * Mean));
	TestTrue(*FString::Printf(TEXT("noise mean %.4f K is within 4 standard errors of 0"), Mean), FMath::Abs(Mean) < 4.0 * NETD / FMath::Sqrt(static_cast<double>(Count)));
	TestTrue(*FString::Printf(TEXT("noise standard deviation %.4f K is within 10%% of NETD %.2f K"), StdDev, NETD), FMath::Abs(StdDev - NETD) < 0.1 * NETD);

	FFrame Next;
	if (Scene.Render(Sensor, Frame + 1, Next))
	{
		TestTrue(*FString::Printf(TEXT("the next frame index changes the noise (%.1f%% of detectors changed)"), 100.0f * FractionChanged(First, Next)), FractionChanged(First, Next) > 0.99f);
	}

	// The shader receives the frame index as a float, exact below 2^24, so both sides take it
	// modulo 2^24 (IRCommon.ush, FIRNoise::Hash4).
	FFrame Wrapped;
	if (Scene.Render(Sensor, Frame + (int64(1) << 24), Wrapped))
	{
		TestTrue(TEXT("frame index 2^24 + 7 renders as frame 7"), First.Radiometric == Wrapped.Radiometric);
	}

	Sensor->SetNoiseSeed(Seed + 1);
	FFrame OtherSeed;
	if (Scene.Render(Sensor, Frame, OtherSeed))
	{
		TestTrue(*FString::Printf(TEXT("another seed changes the noise (%.1f%% of detectors changed)"), 100.0f * FractionChanged(First, OtherSeed)), FractionChanged(First, OtherSeed) > 0.99f);
	}
	return true;
}

IMPLEMENT_SIMPLE_AUTOMATION_TEST(FIRFunctionalSlantRangeTest, "InfraredSensor.Functional.SlantRange", EAutomationTestFlags::EditorContext | EAutomationTestFlags::NonNullRHI | EAutomationTestFlags::EngineFilter)

bool FIRFunctionalSlantRangeTest::RunTest(const FString& Parameters)
{
	// Range along each pixel's view ray (docs/design.md section 3.1). A panel perpendicular to
	// the view axis at PanelDistanceCm has the same depth everywhere, so each pixel's range is
	// FIRGeometry::SlantRangeMeters of its position; checked at zoom 1 and 2, so the field of
	// view the actor passes to the material follows the zoom. An empty view reads the maximum
	// range and the background class.
	FTestScene Scene(*this);
	if (!Scene.Begin())
	{
		return false;
	}
	UStaticMeshComponent* Panel = Scene.AddFullPanel(1.0f, 1);
	UIRSensorComponent* Sensor = Scene.AddSensor(0.0f, Detector, 1, 0.0f, 0);
	if (!Panel || !Sensor)
	{
		return false;
	}

	for (const float Zoom : { 1.0f, 2.0f })
	{
		Sensor->SetZoom(Zoom);
		FFrame Frame;
		if (!Scene.Render(Sensor, 1, Frame))
		{
			return false;
		}
		ExpectRange(*this, FString::Printf(TEXT("zoom %.0f, signal range"), Zoom), Frame, PanelDistanceCm, TanHalfFovOf(Sensor, Detector));

		const auto RadiometricRangeMatches = [&](int32 X, int32 Y, FString& Detail)
		{
			const float Measured = Frame.RadiometricAt(X, Y).B;
			const float Signal = Frame.SignalAt(X, Y).B;
			if (Measured == Signal)
			{
				return true;
			}
			Detail = FString::Printf(TEXT("%.4f m; signal %.4f m"), Measured, Signal);
			return false;
		};
		ExpectEvery(*this, FString::Printf(TEXT("zoom %.0f, radiometric range"), Zoom), Frame.DetectorSize, RadiometricRangeMatches);
	}

	// Looking the other way, at nothing.
	UIRSensorComponent* EmptyView = Scene.AddSensor(180.0f, Detector, 1, 0.0f, 0);
	FFrame Empty;
	if (EmptyView && Scene.Render(EmptyView, 1, Empty))
	{
		const auto EmptyMatches = [&](int32 X, int32 Y, FString& Detail)
		{
			const FLinearColor& P = Empty.SignalAt(X, Y);
			if (P.B == FIRGeometry::MaxRangeMeters && P.G == 0.0f)
			{
				return true;
			}
			Detail = FString::Printf(TEXT("range %.1f m, class %.2f; expected %.0f m, class 0"), P.B, P.G, FIRGeometry::MaxRangeMeters);
			return false;
		};
		ExpectEvery(*this, TEXT("empty view, signal"), Empty.SignalSize, EmptyMatches);
	}
	return true;
}

IMPLEMENT_SIMPLE_AUTOMATION_TEST(FIRFunctionalFarRangeTest, "InfraredSensor.Functional.FarRange", EAutomationTestFlags::EditorContext | EAutomationTestFlags::NonNullRHI | EAutomationTestFlags::EngineFilter)

bool FIRFunctionalFarRangeTest::RunTest(const FString& Parameters)
{
	// Range at long distances (docs/design.md section 3.1: ranges up to
	// FIRGeometry::MaxRangeMeters). The engine's depth decode reads D / (1 + 1e-8 * D), 2% short
	// at 20 km, which IR_SceneDepthFromEngine undoes; a 16-bit signal would space ranges 16 m
	// apart at 20 to 32 km. A panel is moved from 50 m to 50 km in front of a sensor at zoom 10
	// (9 degree field of view); each distance must read as itself within the range tolerance.
	FTestScene Scene(*this);
	if (!Scene.Begin())
	{
		return false;
	}
	UStaticMeshComponent* Panel = Scene.AddFullPanel(1.0f, 1);
	UIRSensorComponent* Sensor = Scene.AddSensor(0.0f, Detector, 1, 0.0f, 0);
	if (!Panel || !Sensor)
	{
		return false;
	}
	Sensor->SetZoom(10.0f);

	for (const float DistanceM : { 50.0f, 600.0f, 2000.0f, 20000.0f, 30000.0f, 50000.0f })
	{
		FTestScene::MoveFullPanel(Panel, 100.0f * DistanceM);
		FFrame Frame;
		if (!Scene.Render(Sensor, 1, Frame))
		{
			return false;
		}
		ExpectRange(*this, FString::Printf(TEXT("panel at %.0f m, signal range"), DistanceM), Frame, 100.0f * DistanceM, TanHalfFovOf(Sensor, Detector));
	}
	return true;
}

IMPLEMENT_SIMPLE_AUTOMATION_TEST(FIRFunctionalTwoSensorsTest, "InfraredSensor.Functional.TwoSensors", EAutomationTestFlags::EditorContext | EAutomationTestFlags::NonNullRHI | EAutomationTestFlags::EngineFilter)

bool FIRFunctionalTwoSensorsTest::RunTest(const FString& Parameters)
{
	// Two sensors in one world (FR-4): each renders its own view with its own settings into its
	// own targets, neither disturbs the other, and both read the shared world conditions.
	FTestScene Scene(*this);
	if (!Scene.Begin())
	{
		return false;
	}
	constexpr int32 FrontClass = 3;
	constexpr int32 BackClass = 4;
	const FIntPoint BackDetector(32, 32);
	UStaticMeshComponent* Front = Scene.AddFullPanel(1.0f, FrontClass);
	UStaticMeshComponent* Back = Scene.AddFullPanel(-1.0f, BackClass);
	UIRSensorComponent* SensorA = Scene.AddSensor(0.0f, Detector, 1, 0.0f, 1);
	UIRSensorComponent* SensorB = Scene.AddSensor(180.0f, BackDetector, 2, 0.0f, 2);
	if (!Front || !Back || !SensorA || !SensorB)
	{
		return false;
	}

	TestTrue(TEXT("each sensor has its own targets"), SensorA->GetSignalTarget() != SensorB->GetSignalTarget() && SensorA->GetRadiometricTarget() != SensorB->GetRadiometricTarget() && SensorA->GetDisplayTarget() != SensorB->GetDisplayTarget());

	// Both frames queued before either is read.
	FFrame A;
	FFrame B;
	if (!Scene.RenderOnly(SensorA, 3) || !Scene.RenderOnly(SensorB, 3) || !Scene.Read(SensorA, A) || !Scene.Read(SensorB, B))
	{
		return false;
	}
	TestEqual(TEXT("sensor A detector size"), A.DetectorSize, Detector);
	TestEqual(TEXT("sensor B detector size"), B.DetectorSize, BackDetector);
	TestEqual(TEXT("sensor B signal size (k = 2)"), B.SignalSize, BackDetector * 2);
	ExpectUniformClass(*this, TEXT("sensor A"), A, FrontClass, AmbientK);
	ExpectUniformClass(*this, TEXT("sensor B"), B, BackClass, AmbientK);

	// Rendering B again leaves A's output alone.
	FFrame AAfter;
	if (Scene.RenderOnly(SensorB, 4) && Scene.Read(SensorA, AAfter))
	{
		TestTrue(TEXT("sensor A's targets are unchanged by sensor B's frame"), Identical(A, AAfter));
	}

	// World conditions are shared: an ambient change reaches both.
	Scene.GetEnvironment()->SetAmbientTemp(AmbientC + 10.0f);
	FFrame AWarm;
	FFrame BWarm;
	if (Scene.Render(SensorA, 5, AWarm) && Scene.Render(SensorB, 5, BWarm))
	{
		ExpectUniformClass(*this, TEXT("sensor A after +10 K ambient"), AWarm, FrontClass, AmbientK + 10.0f);
		ExpectUniformClass(*this, TEXT("sensor B after +10 K ambient"), BWarm, BackClass, AmbientK + 10.0f);
	}
	return true;
}
IMPLEMENT_SIMPLE_AUTOMATION_TEST(FIRFunctionalDiskSinkTest, "InfraredSensor.Functional.DiskSink", EAutomationTestFlags::EditorContext | EAutomationTestFlags::NonNullRHI | EAutomationTestFlags::EngineFilter)

bool FIRFunctionalDiskSinkTest::RunTest(const FString& Parameters)
{
	// The disk sink (docs/design.md sections 6.3 and 6.4, FR-35): frames rendered with noise and
	// edges in view are written as PNG and EXR files equal to the sensor's targets, with one
	// frames.csv row each and a complete manifest. Two read-back slots for six frames, in
	// fixed-step mode, so the sink also has to hold frames until a slot frees.
	constexpr int32 FrameCount = 6;
	FTestScene Scene(*this);
	if (!Scene.Begin())
	{
		return false;
	}
	UStaticMeshComponent* Panel = Scene.AddQuadrantPanel(PanelClass);
	UIRSensorComponent* Sensor = Scene.AddSensor(0.0f, Detector, 2, 0.5f, 77);
	if (!Panel || !Sensor)
	{
		return false;
	}

	FIRDiskSinkOptions Options;
	Options.Label = TEXT("DiskSinkTest");
	Options.OutputRoot = FPaths::ConvertRelativePathToFull(FPaths::Combine(FPaths::AutomationTransientDir(), TEXT("IRDiskSink")));
	Options.Mode = EIRRecordingMode::FixedStep;
	Options.OutputRateHz = 30.0;
	Options.FramesInFlight = 2;
	UIRDiskSink* Sink = NewObject<UIRDiskSink>();
	if (!TestTrue(TEXT("session begins"), Sink->Begin(Options, { Sensor })))
	{
		return false;
	}

	TArray<FFrame> Rendered;
	for (int64 FrameIndex = 0; FrameIndex < FrameCount; ++FrameIndex)
	{
		// The sink enqueues its read-back inside RenderFrameNow; Read reads the same frame for comparison.
		FFrame& Frame = Rendered.AddDefaulted_GetRef();
		if (!Scene.Render(Sensor, FrameIndex, Frame))
		{
			Sink->End();
			return false;
		}
		Sink->Tick();
	}
	Sink->End();

	const FString Session = Sink->GetSessionFolder();
	const FIRRecordingSummary Summary = Sink->GetSummary();
	if (!TestEqual(TEXT("one sensor recorded"), Summary.Sensors.Num(), 1))
	{
		return false;
	}
	const FString Name = Summary.Sensors[0].Name;
	const FString Folder = FPaths::Combine(Session, Name);

	// Manifest.
	FString ManifestText;
	TSharedPtr<FJsonObject> Manifest;
	if (TestTrue(TEXT("manifest.json is written and valid"), FFileHelper::LoadFileToString(ManifestText, *FPaths::Combine(Session, TEXT("manifest.json"))) && FJsonSerializer::Deserialize(TJsonReaderFactory<>::Create(ManifestText), Manifest) && Manifest.IsValid()))
	{
		TestEqual(TEXT("manifest status"), Manifest->GetStringField(TEXT("status")), FString(TEXT("complete")));
		TestEqual(TEXT("manifest mode"), Manifest->GetStringField(TEXT("mode")), FString(TEXT("fixed-step")));
		const TArray<TSharedPtr<FJsonValue>>& Sensors = Manifest->GetArrayField(TEXT("sensors"));
		if (TestEqual(TEXT("manifest lists the sensor"), Sensors.Num(), 1))
		{
			TestEqual(TEXT("frames written"), static_cast<int32>(Sensors[0]->AsObject()->GetNumberField(TEXT("frames_written"))), FrameCount);
			TestEqual(TEXT("frames dropped"), static_cast<int32>(Sensors[0]->AsObject()->GetNumberField(TEXT("frames_dropped"))), 0);
		}
	}

	// frames.csv: the header and one row per frame, in order.
	TArray<FString> Lines;
	FFileHelper::LoadFileToStringArray(Lines, *FPaths::Combine(Folder, TEXT("frames.csv")));
	if (TestEqual(TEXT("frames.csv has a header and one row per frame"), Lines.Num(), FrameCount + 1))
	{
		TestEqual(TEXT("frames.csv header"), Lines[0], FIRRecordingFormat::CsvHeader());
		for (int32 Row = 1; Row < Lines.Num(); ++Row)
		{
			TArray<FString> Fields;
			Lines[Row].ParseIntoArray(Fields, TEXT(","), false);
			TestTrue(*FString::Printf(TEXT("row %d is frame %d with seed 77"), Row, Row - 1), Fields.Num() == 22 && Fields[0] == FString::FromInt(Row - 1) && Fields[21] == TEXT("77"));
		}
	}

	// Images: the EXR holds the radiometric target exactly, the PNG the display value in 8 bits.
	IImageWrapperModule& ImageWrapper = FModuleManager::LoadModuleChecked<IImageWrapperModule>(TEXT("ImageWrapper"));
	for (int32 FrameIndex = 0; FrameIndex < FrameCount; ++FrameIndex)
	{
		const FFrame& Frame = Rendered[FrameIndex];
		TArray64<uint8> Bytes;
		FImage Exr;
		const FString ExrPath = FPaths::Combine(Folder, TEXT("radiometric"), FIRRecordingFormat::FrameFileName(Name, FrameIndex, TEXT("exr")));
		if (TestTrue(*FString::Printf(TEXT("frame %d EXR reads"), FrameIndex), FFileHelper::LoadFileToArray(Bytes, *ExrPath) && ImageWrapper.DecompressImage(Bytes.GetData(), Bytes.Num(), Exr)))
		{
			TestTrue(*FString::Printf(TEXT("frame %d EXR is 32-bit float at detector resolution"), FrameIndex), Exr.Format == ERawImageFormat::RGBA32F && Exr.SizeX == Frame.DetectorSize.X && Exr.SizeY == Frame.DetectorSize.Y);
			if (Exr.Format == ERawImageFormat::RGBA32F && Exr.SizeX == Frame.DetectorSize.X && Exr.SizeY == Frame.DetectorSize.Y)
			{
				const TArrayView64<FLinearColor> Pixels = Exr.AsRGBA32F();
				const auto ExrMatches = [&](int32 X, int32 Y, FString& Detail)
				{
					const FLinearColor& File = Pixels[static_cast<int64>(Y) * Exr.SizeX + X];
					const FLinearColor& Target = Frame.RadiometricAt(X, Y);
					if (File.R == Target.R && File.G == Target.G && File.B == Target.B && File.A == 1.0f)
					{
						return true;
					}
					Detail = FString::Printf(TEXT("file (%.5f, %.2f, %.3f, %.1f); target (%.5f, %.2f, %.3f)"), File.R, File.G, File.B, File.A, Target.R, Target.G, Target.B);
					return false;
				};
				ExpectEvery(*this, FString::Printf(TEXT("frame %d EXR"), FrameIndex), Frame.DetectorSize, ExrMatches);
			}
		}

		FImage Png;
		const FString PngPath = FPaths::Combine(Folder, TEXT("display"), FIRRecordingFormat::FrameFileName(Name, FrameIndex, TEXT("png")));
		if (TestTrue(*FString::Printf(TEXT("frame %d PNG reads"), FrameIndex), FFileHelper::LoadFileToArray(Bytes, *PngPath) && ImageWrapper.DecompressImage(Bytes.GetData(), Bytes.Num(), Png)))
		{
			// To 8-bit BGRA if decoded otherwise, keeping the gamma space so values are not converted.
			Png.ChangeFormat(ERawImageFormat::BGRA8, Png.GammaSpace);
			if (TestTrue(*FString::Printf(TEXT("frame %d PNG is at detector resolution"), FrameIndex), Png.SizeX == Frame.DetectorSize.X && Png.SizeY == Frame.DetectorSize.Y))
			{
				const TArrayView64<FColor> Pixels = Png.AsBGRA8();
				const auto PngMatches = [&](int32 X, int32 Y, FString& Detail)
				{
					const FColor& File = Pixels[static_cast<int64>(Y) * Png.SizeX + X];
					const uint8 Expected = FIRRecordingFormat::DisplayToByte(Frame.DisplayAt(X, Y).R);
					if (File.R == Expected && File.G == Expected && File.B == Expected)
					{
						return true;
					}
					Detail = FString::Printf(TEXT("file %d; expected %d (display %.4f)"), File.R, Expected, Frame.DisplayAt(X, Y).R);
					return false;
				};
				ExpectEvery(*this, FString::Printf(TEXT("frame %d PNG"), FrameIndex), Frame.DetectorSize, PngMatches);
			}
		}
	}

	IFileManager::Get().DeleteDirectory(*Session, false, true);
	return true;
}

/** Scripted recording of the determinism test (docs/phase-5-plan.md section 2 item 3). */
namespace Determinism
{
constexpr int32 Frames = 8;
constexpr int32 WarmupFrames = 3;
constexpr double OutputRateHz = 30.0;
constexpr int32 FastSeed = 101;
constexpr int32 SlowSeed = 202;
constexpr float FastRateHz = 30.0f;
constexpr float SlowRateHz = 15.0f;
constexpr int32 RequestedSupersample = 2;

/** Frames a sensor at RateHz writes in Frames steps at OutputRateHz: its frame index advances on ceil(Frames * RateHz / OutputRateHz) of them. */
int32 ExpectedFrames(float RateHz)
{
	return FMath::CeilToInt32(Frames * RateHz / OutputRateHz - 1.0e-9);
}

FString OutputRoot()
{
	return FPaths::ConvertRelativePathToFull(FPaths::Combine(FPaths::AutomationTransientDir(), TEXT("IRDeterminism")));
}

/**
 * Records a scripted scene through the recorder (UIRRecordingSubsystem::StartRecording) in
 * fixed-step time, one world tick per step (the recorder counts the steps): two sensors on separate rigs
 * (30 Hz and 15 Hz, noise on, Preview fidelity requested over k = 2) that turn with the tick
 * count, and a quadrant panel, its edges in view, that slides away with it. Nothing in the
 * script reads a clock, so every run sees the same scene at the same step.
 */
bool RecordScriptedScene(FAutomationTestBase& Test, const FString& Label, FIRRecordingSummary& OutSummary, FString& OutFolder)
{
	FTestScene Scene(Test);
	if (!Scene.Begin())
	{
		return false;
	}
	UStaticMeshComponent* Panel = Scene.AddQuadrantPanel(PanelClass);
	UIRSensorComponent* Fast = Scene.AddSensor(0.0f, Detector, RequestedSupersample, 0.5f, FastSeed);
	UIRSensorComponent* Slow = Scene.AddSensor(0.0f, Detector, RequestedSupersample, 0.5f, SlowSeed);
	if (!Panel || !Fast || !Slow)
	{
		return false;
	}
	Fast->SetFrameRateHz(FastRateHz);
	Slow->SetFrameRateHz(SlowRateHz);
	AActor* PanelActor = Panel->GetOwner();
	const FVector PanelStart = PanelActor->GetActorLocation();

	UIRRecordingSubsystem* Recording = Scene.GetWorld()->GetSubsystem<UIRRecordingSubsystem>();
	if (!Test.TestNotNull(TEXT("the test world has a recording subsystem"), Recording))
	{
		return false;
	}

	FIRRecordOptions Options;
	Options.FrameCount = Frames;
	Options.WarmupFrames = WarmupFrames;
	Options.Fidelity = EIRFidelity::Preview;
	Options.bBeautyView = false; // no game view in the test world: checks the option is harmless without one
	Options.Label = Label;
	Options.OutputRoot = OutputRoot();
	Options.bEncode = false; // the gate does not assume an encoder, and the test deletes the session at once
	if (!Test.TestTrue(TEXT("recording starts"), Recording->StartRecording(Options)))
	{
		return false;
	}
	const UIRFixedStepTimeStep* TimeStep = UIRFixedStepTimeStep::GetActive();
	Test.TestEqual(TEXT("fixed-step time runs at the fastest sensor's rate"), TimeStep ? TimeStep->GetRateHz() : 0.0, OutputRateHz);
	Test.TestEqual(TEXT("the fidelity preset applies during the recording"), Fast->GetSupersampleFactor(), 1);

	// Warm-up, the written steps, and the step on which the recording ends.
	const int32 ExpectedTicks = WarmupFrames + Frames + 1;
	int32 Ticks = 0;
	while (Recording->IsRecording() && Ticks < ExpectedTicks + 4)
	{
		const double T = Ticks;
		Fast->GetOwner()->SetActorRotation(FRotator(0.25 * T, 0.5 * T, 0.0));
		Slow->GetOwner()->SetActorRotation(FRotator(-0.25 * T, 0.75 * T, 0.0));
		PanelActor->SetActorLocation(PanelStart + FVector(20.0 * T, 0.0, 0.0));
		if (!Scene.Tick(static_cast<float>(1.0 / OutputRateHz)))
		{
			break;
		}
		++Ticks;
	}
	Test.TestEqual(TEXT("the recording ends after its warm-up and frames"), Ticks, ExpectedTicks);
	if (Recording->IsRecording())
	{
		Recording->StopRecording();
	}
	Test.TestNull(TEXT("fixed-step time is removed at the end"), UIRFixedStepTimeStep::GetActive());
	Test.TestEqual(TEXT("the supersample factor is restored at the end"), Fast->GetSupersampleFactor(), RequestedSupersample);

	OutSummary = Recording->GetLastRecordingSummary();
	OutFolder = Recording->GetLastRecordingFolder();
	return Test.TestFalse(TEXT("the recording wrote a session"), OutFolder.IsEmpty());
}

const FIRSensorRecordingSummary* FindBySeed(const FIRRecordingSummary& Summary, int32 Seed)
{
	for (const FIRSensorRecordingSummary& Sensor : Summary.Sensors)
	{
		if (Sensor.StartSettings.NoiseSeed == Seed)
		{
			return &Sensor;
		}
	}
	return nullptr;
}

/** Whether two image files decode to the same pixels; for the message when their bytes differ. */
bool SamePixels(const TArray64<uint8>& A, const TArray64<uint8>& B)
{
	IImageWrapperModule& ImageWrapper = FModuleManager::LoadModuleChecked<IImageWrapperModule>(TEXT("ImageWrapper"));
	FImage ImageA;
	FImage ImageB;
	return ImageWrapper.DecompressImage(A.GetData(), A.Num(), ImageA) && ImageWrapper.DecompressImage(B.GetData(), B.Num(), ImageB) && ImageA.Format == ImageB.Format && ImageA.SizeX == ImageB.SizeX && ImageA.SizeY == ImageB.SizeY && ImageA.RawData == ImageB.RawData;
}

/** Checks one sensor of run A against the same sensor (same seed) of run B, and both against the schedule. */
void CompareSensor(FAutomationTestBase& Test, const FString& FolderA, const FIRSensorRecordingSummary& A, const FString& FolderB, const FIRSensorRecordingSummary& B, float RateHz)
{
	const int32 Expected = ExpectedFrames(RateHz);
	const FString What = FString::Printf(TEXT("%.0f Hz sensor"), RateHz);
	Test.TestEqual(*(What + TEXT(": frames written")), static_cast<int32>(A.FramesWritten), Expected);
	Test.TestEqual(*(What + TEXT(": frames dropped")), static_cast<int32>(A.FramesDropped), 0);
	Test.TestEqual(*(What + TEXT(": first frame")), static_cast<int32>(A.FirstFrame), 0);
	Test.TestEqual(*(What + TEXT(": last frame")), static_cast<int32>(A.LastFrame), Expected - 1);

	// frames.csv: identical in both runs, frame n at simulation time n / rate, Preview fidelity.
	const FString SensorA = FPaths::Combine(FolderA, A.Name);
	const FString SensorB = FPaths::Combine(FolderB, B.Name);
	TArray<FString> LinesA;
	TArray<FString> LinesB;
	FFileHelper::LoadFileToStringArray(LinesA, *FPaths::Combine(SensorA, TEXT("frames.csv")));
	FFileHelper::LoadFileToStringArray(LinesB, *FPaths::Combine(SensorB, TEXT("frames.csv")));
	Test.TestEqual(*(What + TEXT(": frames.csv has a header and one row per frame")), LinesA.Num(), Expected + 1);
	Test.TestEqual(*(What + TEXT(": frames.csv has as many rows in both runs")), LinesB.Num(), LinesA.Num());
	TArray<FString> Columns;
	FIRRecordingFormat::CsvHeader().ParseIntoArray(Columns, TEXT(","), false);
	for (int32 Row = 0; Row < FMath::Min(LinesA.Num(), LinesB.Num()); ++Row)
	{
		if (LinesA[Row].Equals(LinesB[Row], ESearchCase::CaseSensitive))
		{
			continue;
		}
		// Name the first differing column, so a mismatch explains itself.
		TArray<FString> FieldsA;
		TArray<FString> FieldsB;
		LinesA[Row].ParseIntoArray(FieldsA, TEXT(","), false);
		LinesB[Row].ParseIntoArray(FieldsB, TEXT(","), false);
		int32 Column = 0;
		while (Column < FieldsA.Num() && Column < FieldsB.Num() && FieldsA[Column].Equals(FieldsB[Column], ESearchCase::CaseSensitive))
		{
			++Column;
		}
		Test.AddError(FString::Printf(TEXT("%s: frames.csv row %d differs between runs in %s: '%s' and '%s'"), *What, Row,
			Columns.IsValidIndex(Column) ? *Columns[Column] : TEXT("the field count"),
			FieldsA.IsValidIndex(Column) ? *FieldsA[Column] : TEXT(""), FieldsB.IsValidIndex(Column) ? *FieldsB[Column] : TEXT("")));
		break;
	}
	for (int32 Row = 1; Row < LinesA.Num(); ++Row)
	{
		TArray<FString> Fields;
		LinesA[Row].ParseIntoArray(Fields, TEXT(","), false);
		const int32 Frame = Row - 1;
		const bool bScheduled = Fields.Num() == 22 && Fields[0] == FString::FromInt(Frame) && FMath::Abs(FCString::Atod(*Fields[1]) - Frame / static_cast<double>(RateHz)) < 1.0e-9 && Fields[11] == TEXT("1");
		Test.TestTrue(*FString::Printf(TEXT("%s: row %d is frame %d at %d / %.0f s, k = 1"), *What, Row, Frame, Frame, RateHz), bScheduled);
	}

	// Images: byte-identical in both runs; consecutive frames differ (noise and motion).
	struct FKind
	{
		const TCHAR* Folder;
		const TCHAR* Extension;
	};
	const FKind Kinds[] = { { TEXT("radiometric"), TEXT("exr") }, { TEXT("display"), TEXT("png") } };
	TArray64<uint8> PreviousExr;
	for (int32 Frame = 0; Frame < Expected; ++Frame)
	{
		for (const FKind& Kind : Kinds)
		{
			const TCHAR* Extension = Kind.Extension;
			TArray64<uint8> BytesA;
			TArray64<uint8> BytesB;
			const bool bRead = FFileHelper::LoadFileToArray(BytesA, *FPaths::Combine(SensorA, Kind.Folder, FIRRecordingFormat::FrameFileName(A.Name, Frame, Extension))) && FFileHelper::LoadFileToArray(BytesB, *FPaths::Combine(SensorB, Kind.Folder, FIRRecordingFormat::FrameFileName(B.Name, Frame, Extension)));
			if (!Test.TestTrue(*FString::Printf(TEXT("%s: frame %d %s reads in both runs"), *What, Frame, Extension), bRead))
			{
				continue;
			}
			if (BytesA != BytesB)
			{
				Test.AddError(FString::Printf(TEXT("%s: frame %d %s differs between runs (%lld and %lld bytes; decoded pixels %s)"), *What, Frame, Extension, BytesA.Num(), BytesB.Num(), SamePixels(BytesA, BytesB) ? TEXT("equal, so only the file layout differs") : TEXT("differ")));
			}
			if (&Kind == &Kinds[0])
			{
				if (Frame > 0)
				{
					Test.TestTrue(*FString::Printf(TEXT("%s: EXR frames %d and %d differ"), *What, Frame - 1, Frame), BytesA != PreviousExr);
				}
				PreviousExr = MoveTemp(BytesA);
			}
		}
	}
}
} // namespace Determinism

IMPLEMENT_SIMPLE_AUTOMATION_TEST(FIRFunctionalDeterminismTest, "InfraredSensor.Functional.Determinism", EAutomationTestFlags::EditorContext | EAutomationTestFlags::NonNullRHI | EAutomationTestFlags::EngineFilter)

bool FIRFunctionalDeterminismTest::RunTest(const FString& Parameters)
{
	// NFR-7 on one machine (docs/design.md section 5.3): the same scripted scene recorded twice
	// through the recorder, each run in a new world, gives byte-identical PNG and EXR files and
	// identical frames.csv rows. Wall-clock fields (manifest times and throughput) are not
	// compared. Also checks the schedule: one frame per step at the output rate, a slower sensor
	// holding frames, frame indices from 0 after the warm-up.
	FIRRecordingSummary SummaryA;
	FIRRecordingSummary SummaryB;
	FString FolderA;
	FString FolderB;
	const bool bRecorded = Determinism::RecordScriptedScene(*this, TEXT("DeterminismA"), SummaryA, FolderA) && Determinism::RecordScriptedScene(*this, TEXT("DeterminismB"), SummaryB, FolderB);
	if (bRecorded)
	{
		TestEqual(TEXT("manifest status"), SummaryA.Status, FString(TEXT("complete")));
		TestEqual(TEXT("manifest mode"), SummaryA.Mode, FString(TEXT("fixed-step")));
		TestEqual(TEXT("manifest output rate"), SummaryA.OutputRateHz, Determinism::OutputRateHz);
		TestTrue(TEXT("the session folder is named after the label"), FPaths::GetCleanFilename(FolderA).EndsWith(TEXT("_DeterminismA")));

		struct FSensorCase
		{
			int32 Seed;
			float RateHz;
		};
		const FSensorCase Cases[] = { { Determinism::FastSeed, Determinism::FastRateHz }, { Determinism::SlowSeed, Determinism::SlowRateHz } };
		for (const FSensorCase& Case : Cases)
		{
			const FIRSensorRecordingSummary* A = Determinism::FindBySeed(SummaryA, Case.Seed);
			const FIRSensorRecordingSummary* B = Determinism::FindBySeed(SummaryB, Case.Seed);
			if (TestTrue(*FString::Printf(TEXT("both runs recorded the sensor with seed %d"), Case.Seed), A && B))
			{
				Determinism::CompareSensor(*this, FolderA, *A, FolderB, *B, Case.RateHz);
			}
		}
	}

	for (const FString& Folder : { FolderA, FolderB })
	{
		if (!Folder.IsEmpty())
		{
			IFileManager::Get().DeleteDirectory(*Folder, false, true);
		}
	}
	return true;
}
} // namespace IRFunctionalTest

#endif // WITH_DEV_AUTOMATION_TESTS
