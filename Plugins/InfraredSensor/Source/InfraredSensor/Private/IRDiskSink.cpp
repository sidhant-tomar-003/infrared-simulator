#include "IRDiskSink.h"
#include "InfraredSensorModule.h"
#include "IRSensorComponent.h"
#include "IRSensorSettings.h"

#include "Engine/TextureRenderTarget2D.h"
#include "GameFramework/Actor.h"
#include "HAL/FileManager.h"
#include "HAL/PlatformProcess.h"
#include "HAL/PlatformTime.h"
#include "IImageWrapper.h"
#include "ImagePixelData.h"
#include "ImageWriteQueue.h"
#include "ImageWriteTask.h"
#include "Interfaces/IPluginManager.h"
#include "Math/Float16Color.h"
#include "Misc/EngineVersion.h"
#include "Misc/FileHelper.h"
#include "Misc/Paths.h"
#include "Modules/ModuleManager.h"
#include "RenderGraphBuilder.h"
#include "RenderGraphUtils.h"
#include "RendererInterface.h"
#include "RenderingThread.h"
#include "RHIGPUReadback.h"
#include "TextureResource.h"

#include <atomic>

/**
 * One frame on its way from the GPU to disk. The game thread fills the record, marks the slot
 * queued, and enqueues the copy; the copy command marks it copying once the copy is recorded; a
 * render-thread poll copies the read-back into the pixel arrays and marks the slot ready; the
 * game thread then writes it and frees the slot. Shared with render commands, so it outlives
 * any command still holding it.
 *
 * Queued exists because a slot is reused: a poll enqueued while the slot held the previous
 * frame can run after the game thread has reused the slot but before the new copy command.
 * Its read-back is still the previous frame's and reports ready, so a poll that accepted a
 * queued slot would write the previous frame's pixels under the new frame's index (seen in
 * Play-in-Editor, 2026-11-12). Polls accept only copying slots, and render commands run in
 * order, so a poll that sees copying runs after this frame's copy.
 */
struct UIRDiskSink::FReadbackSlot
{
	enum EState : int32
	{
		Free,
		Queued,
		Copying,
		Ready
	};

	std::atomic<int32> State{ Free };
	FIRFrameRecord Record;
	FIntPoint Size = FIntPoint::ZeroValue;
	bool bRadiometric = false;

	// Created on the render thread on first use and reused for later frames.
	TUniquePtr<FRHIGPUTextureReadback> DisplayReadback;
	TUniquePtr<FRHIGPUTextureReadback> RadiometricReadback;

	TArray64<FFloat16Color> DisplayPixels;
	TArray64<FLinearColor> RadiometricPixels;
};

/** One recorded sensor: its output folder, CSV, read-back slots, and totals. */
struct UIRDiskSink::FSensorState
{
	TWeakObjectPtr<UIRSensorComponent> Sensor;
	FString Folder;
	TUniquePtr<FArchive> Csv;
	TArray<TSharedPtr<FReadbackSlot, ESPMode::ThreadSafe>> Slots;

	/** Slots in the order their frames were issued; frames are written in this order. */
	TArray<TSharedPtr<FReadbackSlot, ESPMode::ThreadSafe>> InFlight;

	FIRSensorRecordingSummary Summary;
};

namespace IRDiskSinkPrivate
{
/** How long a fixed-step recording waits for a read-back slot before dropping the frame. */
constexpr double SlotWaitTimeoutSeconds = 30.0;

/** How long End waits for frames still in flight. */
constexpr double DrainTimeoutSeconds = 60.0;

void WriteLine(FArchive& Archive, const FString& Line)
{
	const FTCHARToUTF8 Utf8(*(Line + TEXT("\n")));
	Archive.Serialize(const_cast<ANSICHAR*>(Utf8.Get()), Utf8.Length());
}

/** Copies a locked read-back into Pixels, row by row (the staging texture's rows may be padded). */
template <typename PixelType>
void CopyReadback(FRHIGPUTextureReadback& Readback, const FIntPoint& Size, TArray64<PixelType>& Pixels)
{
	int32 RowPitchInPixels = 0;
	const PixelType* Source = static_cast<const PixelType*>(Readback.Lock(RowPitchInPixels));
	Pixels.SetNumUninitialized(static_cast<int64>(Size.X) * Size.Y);
	if (Source)
	{
		for (int32 Row = 0; Row < Size.Y; ++Row)
		{
			FMemory::Memcpy(&Pixels[static_cast<int64>(Row) * Size.X], Source + static_cast<int64>(Row) * RowPitchInPixels, sizeof(PixelType) * Size.X);
		}
	}
	else
	{
		FMemory::Memzero(Pixels.GetData(), Pixels.Num() * sizeof(PixelType));
	}
	Readback.Unlock();
}

/** Enqueues a read-back of a render target into Readback, on the render thread, after everything already queued. */
void EnqueueTargetCopy(FRHICommandListImmediate& RHICmdList, FTextureRenderTargetResource* Resource, FRHIGPUTextureReadback& Readback, const TCHAR* Name)
{
	FRDGBuilder GraphBuilder(RHICmdList);
	const FRDGTextureRef Texture = GraphBuilder.RegisterExternalTexture(CreateRenderTarget(Resource->GetRenderTargetTexture(), Name));
	AddEnqueueCopyPass(GraphBuilder, &Readback, Texture);
	GraphBuilder.Execute();
}

FString PluginVersion()
{
	const TSharedPtr<IPlugin> Plugin = IPluginManager::Get().FindPlugin(TEXT("InfraredSensor"));
	return Plugin.IsValid() ? Plugin->GetDescriptor().VersionName : FString();
}
} // namespace IRDiskSinkPrivate

bool UIRDiskSink::Begin(const FIRDiskSinkOptions& InOptions, const TArray<UIRSensorComponent*>& Sensors)
{
	if (bRecording)
	{
		UE_LOG(LogInfraredSensor, Warning, TEXT("IR recording: a session is already running in %s."), *SessionFolder);
		return false;
	}

	Options = InOptions;
	Options.FramesInFlight = FMath::Clamp(Options.FramesInFlight, 1, 16);
	const FString Root = Options.OutputRoot.IsEmpty() ? GetDefault<UIRSensorSettings>()->GetOutputRoot() : Options.OutputRoot;
	const FDateTime Now = FDateTime::Now();

	// A unique session folder, even for two sessions started in the same second.
	SessionFolder = FPaths::Combine(Root, FIRRecordingFormat::SessionFolderName(Now, Options.Label));
	for (int32 Suffix = 2; IFileManager::Get().DirectoryExists(*SessionFolder); ++Suffix)
	{
		SessionFolder = FPaths::Combine(Root, FIRRecordingFormat::SessionFolderName(Now, Options.Label) + FString::Printf(TEXT("_%d"), Suffix));
	}

	SensorStates.Reset();
	TSet<FString> UsedNames;
	for (UIRSensorComponent* Sensor : Sensors)
	{
		if (!IsValid(Sensor) || !Sensor->GetDisplayTarget() || !Sensor->GetRadiometricTarget())
		{
			continue;
		}

		// Folder name: the actor's, with the component's when the actor has several sensors.
		const AActor* Owner = Sensor->GetOwner();
		TArray<UIRSensorComponent*> OwnerSensors;
		if (Owner)
		{
			Owner->GetComponents(OwnerSensors);
		}
		FString Name = FIRRecordingFormat::SanitizeName(Owner ? Owner->GetActorNameOrLabel() : Sensor->GetName());
		if (OwnerSensors.Num() > 1)
		{
			Name += TEXT("_") + FIRRecordingFormat::SanitizeName(Sensor->GetName());
		}
		const FString BaseName = Name;
		for (int32 Suffix = 2; UsedNames.Contains(Name); ++Suffix)
		{
			Name = FString::Printf(TEXT("%s_%d"), *BaseName, Suffix);
		}
		UsedNames.Add(Name);

		TSharedPtr<FSensorState> State = MakeShared<FSensorState>();
		State->Sensor = Sensor;
		State->Folder = FPaths::Combine(SessionFolder, Name);
		const bool bFolders = IFileManager::Get().MakeDirectory(*FPaths::Combine(State->Folder, TEXT("display")), true) && (!Options.bRadiometric || IFileManager::Get().MakeDirectory(*FPaths::Combine(State->Folder, TEXT("radiometric")), true));
		State->Csv.Reset(bFolders ? IFileManager::Get().CreateFileWriter(*FPaths::Combine(State->Folder, TEXT("frames.csv"))) : nullptr);
		if (!State->Csv)
		{
			UE_LOG(LogInfraredSensor, Error, TEXT("IR recording: cannot create the output of %s in %s."), *Name, *State->Folder);
			SensorStates.Reset();
			return false;
		}
		IRDiskSinkPrivate::WriteLine(*State->Csv, FIRRecordingFormat::CsvHeader());

		for (int32 Index = 0; Index < Options.FramesInFlight; ++Index)
		{
			State->Slots.Add(MakeShared<FReadbackSlot, ESPMode::ThreadSafe>());
		}
		State->Summary.Name = Name;
		State->Summary.ActorName = Owner ? Owner->GetName() : FString();
		State->Summary.StartSettings = Sensor->MakeSnapshot();
		SensorStates.Add(State);
	}

	if (SensorStates.Num() == 0)
	{
		UE_LOG(LogInfraredSensor, Warning, TEXT("IR recording: no sensor that has begun play to record."));
		return false;
	}

	Summary = FIRRecordingSummary();
	Summary.Status = TEXT("recording");
	Summary.Mode = Options.Mode == EIRRecordingMode::FixedStep ? TEXT("fixed-step") : TEXT("live");
	Summary.Source = Options.Source.IsEmpty() ? Options.Label : Options.Source;
	Summary.PluginVersion = IRDiskSinkPrivate::PluginVersion();
	Summary.EngineVersion = FEngineVersion::Current().ToString();
	Summary.OutputRateHz = Options.OutputRateHz;
	Summary.bRadiometric = Options.bRadiometric;
	Summary.FramesInFlight = Options.FramesInFlight;
	Summary.StartedUtc = FDateTime::UtcNow();
	StartWallSeconds = FPlatformTime::Seconds();
	bRecording = true;
	WriteManifest();

	for (const TSharedPtr<FSensorState>& State : SensorStates)
	{
		State->Sensor->AddFrameSink(this);
	}
	UE_LOG(LogInfraredSensor, Display, TEXT("IR recording (%s): %d sensors to %s"), *Summary.Mode, SensorStates.Num(), *SessionFolder);
	return true;
}

void UIRDiskSink::OnSensorFrame(const FIRSensorFrame& Frame)
{
	FSensorState* State = bRecording ? FindState(Frame.Sensor) : nullptr;
	if (!State || !Frame.DisplayTarget || !Frame.RadiometricTarget)
	{
		return;
	}

	const TSharedPtr<FReadbackSlot, ESPMode::ThreadSafe> Slot = AcquireSlot(*State);
	if (!Slot)
	{
		++State->Summary.FramesDropped;
		return;
	}

	Slot->Record.FrameIndex = Frame.FrameIndex;
	Slot->Record.SimTimeSeconds = Frame.SimTimeSeconds;
	Slot->Record.Pose = Frame.Pose;
	Slot->Record.Settings = Frame.Settings;
	Slot->Size = FIntPoint(Frame.RadiometricTarget->SizeX, Frame.RadiometricTarget->SizeY);
	Slot->bRadiometric = Options.bRadiometric;
	Slot->State = FReadbackSlot::Queued;
	State->InFlight.Add(Slot);

	// Queued after the frame's stage 2 draws, so the copy reads this frame before the next
	// frame can overwrite the targets.
	FTextureRenderTargetResource* DisplayResource = Frame.DisplayTarget->GameThread_GetRenderTargetResource();
	FTextureRenderTargetResource* RadiometricResource = Options.bRadiometric ? Frame.RadiometricTarget->GameThread_GetRenderTargetResource() : nullptr;
	ENQUEUE_RENDER_COMMAND(IRDiskSinkCopy)
	(
		[Slot, DisplayResource, RadiometricResource](FRHICommandListImmediate& RHICmdList)
		{
			if (!Slot->DisplayReadback)
			{
				Slot->DisplayReadback = MakeUnique<FRHIGPUTextureReadback>(TEXT("IRDiskSinkDisplay"));
			}
			IRDiskSinkPrivate::EnqueueTargetCopy(RHICmdList, DisplayResource, *Slot->DisplayReadback, TEXT("IRDiskSinkDisplay"));
			if (RadiometricResource)
			{
				if (!Slot->RadiometricReadback)
				{
					Slot->RadiometricReadback = MakeUnique<FRHIGPUTextureReadback>(TEXT("IRDiskSinkRadiometric"));
				}
				IRDiskSinkPrivate::EnqueueTargetCopy(RHICmdList, RadiometricResource, *Slot->RadiometricReadback, TEXT("IRDiskSinkRadiometric"));
			}
			// From here on a poll may read this frame's copy back.
			Slot->State = FReadbackSlot::Copying;
		});
}

TSharedPtr<UIRDiskSink::FReadbackSlot, ESPMode::ThreadSafe> UIRDiskSink::AcquireSlot(FSensorState& State)
{
	const auto FindFree = [&State]() -> TSharedPtr<FReadbackSlot, ESPMode::ThreadSafe>
	{
		for (const TSharedPtr<FReadbackSlot, ESPMode::ThreadSafe>& Slot : State.Slots)
		{
			if (Slot->State == FReadbackSlot::Free)
			{
				return Slot;
			}
		}
		return nullptr;
	};

	ProcessReadySlots();
	TSharedPtr<FReadbackSlot, ESPMode::ThreadSafe> Slot = FindFree();
	if (Slot || Options.Mode == EIRRecordingMode::Live)
	{
		return Slot;
	}

	// Fixed-step: hold this frame until the oldest one in flight has been written.
	const double Deadline = FPlatformTime::Seconds() + IRDiskSinkPrivate::SlotWaitTimeoutSeconds;
	while (!Slot && FPlatformTime::Seconds() < Deadline)
	{
		EnqueuePoll();
		FlushRenderingCommands();
		ProcessReadySlots();
		Slot = FindFree();
		if (!Slot)
		{
			FPlatformProcess::Sleep(0.0005f);
		}
	}
	if (!Slot)
	{
		UE_LOG(LogInfraredSensor, Error, TEXT("IR recording: no read-back slot of %s freed within %.0f s; frame dropped."), *State.Summary.Name, IRDiskSinkPrivate::SlotWaitTimeoutSeconds);
	}
	return Slot;
}

void UIRDiskSink::EnqueuePoll()
{
	TArray<TSharedPtr<FReadbackSlot, ESPMode::ThreadSafe>> Copying;
	for (const TSharedPtr<FSensorState>& State : SensorStates)
	{
		for (const TSharedPtr<FReadbackSlot, ESPMode::ThreadSafe>& Slot : State->InFlight)
		{
			if (Slot->State == FReadbackSlot::Queued || Slot->State == FReadbackSlot::Copying)
			{
				Copying.Add(Slot);
			}
		}
	}
	if (Copying.Num() == 0)
	{
		return;
	}

	ENQUEUE_RENDER_COMMAND(IRDiskSinkPoll)
	(
		[Copying = MoveTemp(Copying)](FRHICommandListImmediate& RHICmdList)
		{
			for (const TSharedPtr<FReadbackSlot, ESPMode::ThreadSafe>& Slot : Copying)
			{
				// A queued slot's copy has not been recorded yet: its read-back still holds an earlier frame.
				if (Slot->State != FReadbackSlot::Copying || !Slot->DisplayReadback || !Slot->DisplayReadback->IsReady())
				{
					continue;
				}
				if (Slot->bRadiometric && (!Slot->RadiometricReadback || !Slot->RadiometricReadback->IsReady()))
				{
					continue;
				}
				IRDiskSinkPrivate::CopyReadback(*Slot->DisplayReadback, Slot->Size, Slot->DisplayPixels);
				if (Slot->bRadiometric)
				{
					IRDiskSinkPrivate::CopyReadback(*Slot->RadiometricReadback, Slot->Size, Slot->RadiometricPixels);
				}
				Slot->State = FReadbackSlot::Ready;
			}
		});
}

void UIRDiskSink::ProcessReadySlots()
{
	for (const TSharedPtr<FSensorState>& State : SensorStates)
	{
		// Oldest first, and only while the oldest is ready, so frames are written in order.
		while (State->InFlight.Num() > 0 && State->InFlight[0]->State == FReadbackSlot::Ready)
		{
			const TSharedPtr<FReadbackSlot, ESPMode::ThreadSafe> Slot = State->InFlight[0];
			State->InFlight.RemoveAt(0);
			WriteFrame(*State, *Slot);
			Slot->State = FReadbackSlot::Free;
		}
	}
}

void UIRDiskSink::WriteFrame(FSensorState& State, FReadbackSlot& Slot)
{
	IImageWriteQueue& Queue = FModuleManager::LoadModuleChecked<IImageWriteQueueModule>(TEXT("ImageWriteQueue")).GetWriteQueue();
	const bool bBlock = Options.Mode == EIRRecordingMode::FixedStep;
	const FString& Name = State.Summary.Name;
	const int64 FrameIndex = Slot.Record.FrameIndex;

	// Display: the palette-applied value as 8-bit grey (docs/design.md section 6.4).
	TArray64<FColor> DisplayPixels;
	DisplayPixels.SetNumUninitialized(Slot.DisplayPixels.Num());
	for (int64 Index = 0; Index < Slot.DisplayPixels.Num(); ++Index)
	{
		const uint8 Value = FIRRecordingFormat::DisplayToByte(Slot.DisplayPixels[Index].R.GetFloat());
		DisplayPixels[Index] = FColor(Value, Value, Value, 255);
	}
	TUniquePtr<FImageWriteTask> DisplayTask = MakeUnique<FImageWriteTask>();
	DisplayTask->Filename = FPaths::Combine(State.Folder, TEXT("display"), FIRRecordingFormat::FrameFileName(Name, FrameIndex, TEXT("png")));
	DisplayTask->Format = EImageFormat::PNG;
	DisplayTask->PixelData = MakeUnique<TImagePixelData<FColor>>(Slot.Size, MoveTemp(DisplayPixels));
	TFuture<bool> DisplayWritten = Queue.Enqueue(MoveTemp(DisplayTask), bBlock);
	if (DisplayWritten.IsReady() && !DisplayWritten.Get())
	{
		// Live capture with the write queue full.
		++State.Summary.FramesDropped;
		return;
	}

	if (Slot.bRadiometric)
	{
		// R temperature (K), G class ID, B range (m); A is reserved and written as 1.
		TArray64<FLinearColor> RadiometricPixels = MoveTemp(Slot.RadiometricPixels);
		for (FLinearColor& Pixel : RadiometricPixels)
		{
			Pixel.A = 1.0f;
		}
		TUniquePtr<FImageWriteTask> RadiometricTask = MakeUnique<FImageWriteTask>();
		RadiometricTask->Filename = FPaths::Combine(State.Folder, TEXT("radiometric"), FIRRecordingFormat::FrameFileName(Name, FrameIndex, TEXT("exr")));
		RadiometricTask->Format = EImageFormat::EXR;
		RadiometricTask->PixelData = MakeUnique<TImagePixelData<FLinearColor>>(Slot.Size, MoveTemp(RadiometricPixels));
		Queue.Enqueue(MoveTemp(RadiometricTask), bBlock);
	}

	IRDiskSinkPrivate::WriteLine(*State.Csv, FIRRecordingFormat::CsvRow(Slot.Record));
	++State.Summary.FramesWritten;
	State.Summary.FirstFrame = State.Summary.FirstFrame < 0 ? FrameIndex : State.Summary.FirstFrame;
	State.Summary.LastFrame = FrameIndex;
}

void UIRDiskSink::Tick()
{
	if (!bRecording)
	{
		return;
	}
	ProcessReadySlots();
	EnqueuePoll();
}

bool UIRDiskSink::Drain(double TimeoutSeconds)
{
	const double Deadline = FPlatformTime::Seconds() + TimeoutSeconds;
	const auto AnyInFlight = [this]()
	{
		for (const TSharedPtr<FSensorState>& State : SensorStates)
		{
			if (State->InFlight.Num() > 0)
			{
				return true;
			}
		}
		return false;
	};
	while (AnyInFlight())
	{
		if (FPlatformTime::Seconds() > Deadline)
		{
			return false;
		}
		EnqueuePoll();
		FlushRenderingCommands();
		ProcessReadySlots();
		if (AnyInFlight())
		{
			FPlatformProcess::Sleep(0.0005f);
		}
	}
	return true;
}

void UIRDiskSink::End(const FString& Status)
{
	if (!bRecording)
	{
		return;
	}
	for (const TSharedPtr<FSensorState>& State : SensorStates)
	{
		if (UIRSensorComponent* Sensor = State->Sensor.Get())
		{
			Sensor->RemoveFrameSink(this);
		}
	}

	if (!Drain(IRDiskSinkPrivate::DrainTimeoutSeconds))
	{
		for (const TSharedPtr<FSensorState>& State : SensorStates)
		{
			State->Summary.FramesDropped += State->InFlight.Num();
			State->InFlight.Reset();
		}
		UE_LOG(LogInfraredSensor, Error, TEXT("IR recording: frames still in flight after %.0f s were dropped."), IRDiskSinkPrivate::DrainTimeoutSeconds);
	}

	// Every image task queued so far is written when this fence is reached.
	FModuleManager::LoadModuleChecked<IImageWriteQueueModule>(TEXT("ImageWriteQueue")).GetWriteQueue().CreateFence().Wait();

	for (const TSharedPtr<FSensorState>& State : SensorStates)
	{
		if (State->Csv)
		{
			State->Csv->Close();
			State->Csv.Reset();
		}
	}

	bRecording = false;
	Summary.Status = Status;
	Summary.FinishedUtc = FDateTime::UtcNow();
	Summary.WallClockSeconds = FMath::Max(FPlatformTime::Seconds() - StartWallSeconds, 1.0e-6);
	WriteManifest();

	const FIRRecordingSummary Final = GetSummary();
	int64 Written = 0;
	int64 Dropped = 0;
	for (const FIRSensorRecordingSummary& Sensor : Final.Sensors)
	{
		Written += Sensor.FramesWritten;
		Dropped += Sensor.FramesDropped;
	}
	UE_LOG(LogInfraredSensor, Display, TEXT("IR recording %s: %lld frames written, %lld dropped, %.2f s (%.1f frames/s), in %s"), *Status, Written, Dropped, Final.WallClockSeconds, static_cast<double>(Written) / Final.WallClockSeconds, *SessionFolder);

	// The render thread holds no slot any more (Drain flushed it).
	FlushRenderingCommands();
	SensorStates.Reset();
	FinalSensors = Final.Sensors;
}

FIRRecordingSummary UIRDiskSink::GetSummary() const
{
	FIRRecordingSummary Result = Summary;
	Result.Sensors.Reset();
	if (SensorStates.Num() == 0)
	{
		Result.Sensors = FinalSensors;
		return Result;
	}
	for (const TSharedPtr<FSensorState>& State : SensorStates)
	{
		Result.Sensors.Add(State->Summary);
	}
	return Result;
}

void UIRDiskSink::WriteManifest()
{
	const FString Path = FPaths::Combine(SessionFolder, TEXT("manifest.json"));
	if (!FFileHelper::SaveStringToFile(FIRRecordingFormat::ManifestJson(GetSummary()), *Path, FFileHelper::EEncodingOptions::ForceUTF8WithoutBOM))
	{
		UE_LOG(LogInfraredSensor, Error, TEXT("IR recording: cannot write %s."), *Path);
	}
}

UIRDiskSink::FSensorState* UIRDiskSink::FindState(const UIRSensorComponent* Sensor) const
{
	for (const TSharedPtr<FSensorState>& State : SensorStates)
	{
		if (State->Sensor.Get() == Sensor)
		{
			return State.Get();
		}
	}
	return nullptr;
}

void UIRDiskSink::BeginDestroy()
{
	// An owner that forgot End still gets complete files.
	End();
	Super::BeginDestroy();
}
