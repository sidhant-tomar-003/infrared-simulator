# Phase 5 Implementation Plan: Recording and Replay

Companion to `requirements.md` (section 5, Phase 5; acceptance criteria in section 4.5;
FR-30 to FR-37, NFR-3, NFR-6, NFR-7), `design.md` (sections 5 and 6, 8.1), and
`asset-reference.md`. This plan is the build order for Phase 5, divided into checkpoints.

Status: agreed 2026-11-08. The requirement changes of section 2 are applied to
`requirements.md` and `design.md`.

## 1. Review of the Phase 5 requirements

The Phase 5 requirements and `design.md` section 6 were written before Phases 3 and 4.
What those phases changed:

- **The stage 2 alpha channel is not usable.** The draw into the sensor's targets leaves
  alpha at 0 (the reason the display widget has its own UI material, Phase 3). `design.md`
  section 6.4 puts the noise-free temperature in the radiometric EXR's A channel, which the
  current pipeline cannot write without a further draw per frame.
- **Rendering a chosen frame exists.** `RenderFrameNow` (Phase 4) renders a frame for an
  explicit frame index, and the functional tests drive a transient world without Play-in-
  Editor. A recording-path test can therefore run in the gate: step a scripted scene in
  fixed time, write frames through the disk sink, and compare two runs file by file.
- **The test world can be ticked with a fixed delta directly.** The recorder needs a time
  source (the engine's custom time step in Play-in-Editor, the test's own tick in the
  gate), so the recorder is separated from where its time comes from.
- **Simulation time accumulates float deltas.** In fixed-step mode the world's time is a
  sum of single-precision deltas (1/30 s is not exact). The frame index stays correct
  (`FIRTiming` tolerance), but simulation time in the CSV drifts from `index / rate` by
  about 6e-8 per frame. In fixed-step mode the clock can count steps instead, which is
  exact.
- **The gate cannot assume an encoder.** MP4 encoding needs ffmpeg on the machine. The
  encoder step is tested by unit tests of its argument expansion and checked manually.
- **Two carried items from Phase 3** (`phase-3-plan.md` section 6): Sequencer write-through
  for every animatable property (Sequencer calls the `Set<Property>` setters), and
  recording with the beauty view disabled.
- **Cross-GPU tolerance** (NFR-7, second half) cannot be measured with one GPU.

## 2. Proposed requirement changes

1. **Radiometric EXR channels.** R apparent temperature with noise (K), G class ID, B range
   (m); A is reserved and written as 1, so a later noise-free channel there leaves the file
   layout unchanged. The noise-free temperature moves to `backlog.md` (it needs a third
   stage 2 draw or a multiple-render-target material). It stays recoverable: the noise is a
   function of detector position, frame index, and seed (`FIRNoise` in `IRMath.h`; both
   recorded in `frames.csv`), equal to the GPU's within 1e-3 K, and a second render of the
   same take with NETD 0 gives noise-free frames exactly. FR-35 already asks only for
   temperature and class ID; `design.md` section 6.4 changes. Agreed 2026-11-08.
2. **Exact fixed-step time.** In fixed-step mode simulation time is `step index * interval`,
   counted by the time step, not accumulated deltas. FR-32 is unchanged in intent;
   `design.md` section 5.2 records the mechanism.
3. **Automated determinism test in the gate.** A functional test records a short scripted
   scene twice in fixed-step time (a moving sensor and panels, noise on) and requires
   byte-identical EXR files and identical CSV rows (wall-clock fields excluded). The Take
   Recorder acceptance (section 4.5) stays a manual check.
4. **Throughput is recorded by the recorder.** Each manifest records wall-clock duration
   and frames per second of the recording, so NFR-3's recording figure is read from a real
   recording, not a separate benchmark.
5. **Cross-GPU tolerance deferred.** NFR-7's same-machine identity is tested; the
   cross-GPU tolerance is documented as unmeasured until a second GPU is available
   (`backlog.md`).
6. **Recorder entry points.** A console command `IR.Record <Sequence> [Fidelity=...]
   [Rate=...] [BeautyView=0|1]` and a Blueprint-callable function, in Play-in-Editor or
   `-game`; editor builds only (packaged recording stays in `backlog.md`).
7. **Relative range precision** (added 2026-11-12, checkpoint 4). NFR-2 gains a precision
   clause: recorded range has an error of at most 1e-5 of the range, or 2 mm where that is
   larger, at every distance up to the maximum range (60 km), rather than a fixed step that
   grows with distance. The 16-bit
   signal target spaced ranges 16 m apart at 20 to 32 km and 32 m beyond, which rules out
   long-range sensors; found while checking checkpoint 3's recordings.

## 3. Design decisions to settle in the first checkpoint

Confirmed by a spike against the UE 5.5 source and a trial in the editor before the rest
is built. Results (checkpoint 1) follow each item.

- **Fixed-step time source.** An `UEngineCustomTimeStep` subclass (as Movie Render Queue
  does) or `FApp::SetUseFixedTimeStep` with a fixed delta. Criteria: works in
  Play-in-Editor and `-game`, never waits for the wall clock, and restores cleanly.
  Result: a custom time step. `UEngine::UpdateTimeAndHandleMaxTickRate` hands the frame's
  timing to it and, when it returns false, skips the engine's own time step and its
  frame-rate limit, so nothing waits for the wall clock (`t.MaxFPS` has no effect while it
  is installed). `UMoviePipelineCustomTimeStep::UpdateTimeStep` uses the same sequence.
  `UIRFixedStepTimeStep` removes itself when a Play-in-Editor session ends.
- **Sequencer and our properties.** Whether Sequencer evaluates each `Interp` property
  through its `Set<Property>` setter (validation and `OnSettingsChanged` run) for every
  property type used (float, int32, enum, `FIntPoint`), checked on a small sequence.
  Result: yes. `FTrackInstancePropertyBindings` calls a `UFUNCTION` named `Set` plus the
  property name when the class has one, and `FPropertyRegistry::ResolveFastProperty` writes
  the property directly only when it has none. All nine `Interp` properties of the sensor
  and the environment's one are float, int32, or enum (no `FIntPoint`), and each has its
  setter. Checked by the unit test `InfraredSensor.Sequencer.Setters` through Sequencer's
  own binding class, instead of a sequence asset.
- **What Take Recorder records.** Whether a take of a live flight records the rig and
  sensor transforms and the sensor's and environment's `Interp` properties without extra
  configuration, or needs a recording setting documented in `asset-reference.md`.
  Result from the source: an actor source lists every `Interp` property of the actor and
  its components that a track recorder can handle (`TakeRecorderActorSource.cpp`), the
  generic property recorder handles bool, byte, enum, int32, float, double, string, and
  vector and colour structs (`MovieScenePropertyTrackRecorder.cpp`), and listed properties
  default to recorded. So no configuration is expected; confirmed on a real take at
  checkpoint 6.
- **Image writing.** `ImageWriteQueue` writes PNG from 8-bit data and EXR from
  `FLinearColor` data; confirm the EXR is 32-bit float with ZIP compression, and how the
  display value maps to 8 bits (the display value directly, without an sRGB curve, compared
  by eye with the widget). Result from the source: `FImageWriteTask` compresses through the
  image wrapper module, whose EXR writer stores 32-bit data as `FLOAT` channels and uses ZIP
  compression unless the quality is "uncompressed" (`ExrImageWrapper.cpp`). The 8-bit
  mapping is checked by eye in checkpoint 2.
- **Read-back.** `FRHIGPUTextureReadback` per target, enqueued right after the frame's
  stage 2 draws on the render thread, so the next frame cannot overwrite the target before
  the copy; a small pool per sensor (4 frames in flight). Result from the source: the class
  provides `EnqueueCopy`, a non-blocking `IsReady`, and `Lock` with the row pitch
  (`RHIGPUReadback.h`); used in checkpoint 2.

## 4. Checkpoints

### Checkpoint 1: Fixed-step clock and spikes

- `UIRFixedStepTimeStep` (or the alternative from section 3): fixed delta at the output
  rate, step counter, install and restore. `UIRSimClockSubsystem` reads the step count in
  fixed-step mode.
- Unit tests: simulation time and frame index exact over one hour of steps at 30 and 60 Hz;
  slower sensors hold frames.
- Spikes of section 3, with results recorded in this plan.
- As built: `UIRFixedStepTimeStep` (`Install`, `Uninstall`, `GetActive`), the console
  command `IR.FixedStep <RateHz> [LogSteps]`, `FIRTiming::StepTime`, and
  `UIRSimClockSubsystem::IsFixedStep`; unit tests `InfraredSensor.Clock.StepTime` and
  `InfraredSensor.Sequencer.Setters`; a verbose log line per sensor frame
  (`LogInfraredSensor`).

Verify: in Play-in-Editor with fixed-step mode on, the sensor renders one frame per engine
frame with consecutive indices, whatever the editor's frame rate, and simulation time equals
`steps / rate`; leaving Play-in-Editor restores realtime.

Verified 2026-11-12 (editor log): after `IR.FixedStep 30 10` a 30 Hz sensor rendered frames
0, 1, 2, ... one per step, and an 8.7 Hz sensor its frame `k` at step `ceil(30 k / 8.7)`
(steps 4, 7, 11, 14, 18, 21); step `n` logged simulation time `n / 30` exactly; ending Play-in-
Editor removed the time step after 3486 steps (116.167 s). The install frame itself renders
frame 0 (simulation time 0 before the first step), so frame 0 is rendered one engine frame
early; the recorder waits for the first step before warm-up (checkpoint 3). A benchmark run
under fixed-step time reported every frame as 33.33 ms, because it reads the engine's delta
time; `IR.Benchmark` now refuses to start while fixed-step time is installed.

### Checkpoint 2: Disk sink and outputs

- Parameter snapshot on `FIRSensorFrame` (the FR-35 metadata fields).
- `UIRDiskSink`: asynchronous read-back, PNG and EXR through `ImageWriteQueue`, bounded
  frames in flight (fixed-step: hold the next frame; live: drop and count), `frames.csv`
  per sensor, `manifest.json` per session, the output layout of `design.md` section 6.4.
- Settings on `UIRSensorSettings`: output root (`Saved/IRRecordings`), warm-up frames (30),
  radiometric output on or off.
- Live capture (FR-37): attach the disk sink on the realtime clock from a console command
  (`IR.Capture Start|Stop`).
- Tests: unit tests of the CSV row and manifest formatting; a functional test that writes
  frames from the test world and compares the EXR's pixels with the radiometric read-back
  and the PNG's with the display read-back.

- As built: `FIRSensorSnapshot` on `FIRSensorFrame` (`UIRSensorComponent::MakeSnapshot`);
  `FIRRecordingFormat` (names, CSV, 8-bit display value, manifest); `UIRDiskSink`;
  `UIRRecordingSubsystem` with `IR.Capture Start [Label] | Stop`; settings `OutputRoot`,
  `WarmupFrames`, `bWriteRadiometric`, `FramesInFlight`. `frames.csv` gains `thermal_span_k`
  (the display mapping depends on it). Tests: `InfraredSensor.Recording.Names`, `.Csv`,
  `.DisplayByte`, `.Manifest`, and `InfraredSensor.Functional.DiskSink`.

Verify: a live capture in Play-in-Editor writes the layout of section 6.4; the EXR opens
in an image tool with kelvin values; the CSV and manifest hold the documented fields.

Verified 2026-11-12 (45 tests passed; sessions `20261112-115435_LiveTest` and
`20261112-115519_FixedTest`, two sensors: Boson+ 640×512 `k = 1` white-hot at 30 Hz, Lepton
160×120 `k = 4` black-hot at 8.7 Hz):

- Both manifests complete, 0 frames dropped; PNG, EXR, and CSV counts equal per sensor.
- Fixed-step: 994 frames in 14.1 s (70.6 frames per second over both sensors); frame indices
  contiguous; simulation time an exact multiple of 1/30 s (to the nine written decimals).
- Live: 976 frames in 27.3 s; the frame indices skip where the editor hitched (12 frames of
  the 30 Hz sensor and 2 of the 8.7 Hz sensor around 71.2 s of simulation time), which the
  realtime clock allows (`design.md` section 5.1); the sink dropped none. A zoom during the
  capture shows as nine field-of-view values in the CSV.
- EXR (decoded independently with OpenEXR 3.5): `FLOAT` RGBA, ZIP compression, A = 1, class
  IDs integral. At `k = 1` each class's mean temperature is ambient plus its profile offset
  to 0.001 K and its standard deviation 0.030 K (NETD 0.03 K); the water class reads −3 K,
  confirming the negative-emissive fix in recorded output. At `k = 4` class means move
  towards their neighbours because 160×120 detectors average many edge blocks, as
  integration should.
- PNG: grey, opaque, and within one level of the display value recomputed from the EXR
  (`0.5 + (T − ambient) / span`, inverted for black-hot) for every pixel; matches the widget
  by eye.
- Size: about 1.2 MB per 640×512 frame (EXR) plus 40 kB (PNG); a 60 s, 30 Hz H30T clip
  (1280×1024) will be about 8.5 GB, to keep in mind for the checkpoint 6 measurement.

### Checkpoint 3: Recorder (render mode)

- `UIRRecorder` (a world subsystem): load the sequence, resolve the sensors, install the
  fixed-step time step at the output rate (the highest active sensor rate unless
  overridden), apply the fidelity preset, optionally disable beauty-view world rendering,
  run warm-up frames, play, write, then restore everything and flush the sinks.
- Entry points of section 2 item 6.
- Functional test: the determinism test of section 2 item 3, through the recorder with a
  scripted driver instead of a sequence.

- As built: the recorder is part of `UIRRecordingSubsystem` (`StartRecording` with
  `FIRRecordOptions`, `StopRecording`, `IsRecording`, `OnRecordingFinished`), not a separate
  `UIRRecorder`: the subsystem already owned and ticked the session's sink, and one owner
  keeps a recording and a live capture apart (`design.md` section 15). It sets the
  sequence's time on each step before the actors tick (a player it creates and never
  starts) rather than letting the player advance by the fixed delta. `IR.Record` takes the
  sequence as a path, `Frames` without one, and `Rate`, `Fidelity` (`Preview`, `Standard`,
  `Reference`, `Custom`), `BeautyView`, `Warmup`, and `Label`; `IR.Record Stop` ends early
  (manifest status `stopped`). Supporting changes: `UIRFixedStepTimeStep::RestartAtZero`,
  `SetManualStepping` and `AdvanceStep`; `UIRSensorComponent::ResetFrameCadence`; the disk
  sink's manifest `source` (the sequence path) and end status; module dependency
  `LevelSequence`. Test: `InfraredSensor.Functional.Determinism` (`design.md` section 14).
- The install-frame quirk of checkpoint 1 does not reach recordings: simulation time
  restarts at 0 on the first frame after the warm-up, whatever ran before it.
- First Play-in-Editor run (2026-11-12): a recording without a sequence lost 125 and 169
  steps while a second `IR.Record` was typed during it. The engine kept running frames,
  each advancing the step count, but the play world did not tick its actors (no
  pre-actor-tick callback) until the command was entered, so no sensor rendered those
  steps. The recorder now counts the steps itself, one per tick of its world (manual
  stepping), so frames the world does not tick delay the recording instead of skipping
  frames. The determinism test is unchanged apart from dropping its `bManualStep` option,
  which this made unnecessary.
- Second Play-in-Editor run (2026-11-12): two sequence recordings, and two 300-frame
  recordings of a static view, gave identical `frames.csv` files but not identical images.
  Two causes:
  - A read-back race in the disk sink, now fixed. Some files held the previous frame
    exactly (run B's frame 51 of the 8.7 Hz sensor equals frame 50 byte for byte; run A's
    frame 53 equals 52). A poll enqueued while a slot held frame n could run after the slot
    was reused for frame n + 1 but before that frame's copy; the read-back still held frame
    n and reported ready. Slots now pass through a queued state, and polls accept only slots
    whose copy command has run. The functional tests flush the render thread too often to
    hit it.
  - Open: on the 640×512 sensor with a static view, 8 pixels (6 of them in mirror-image
    pairs about the image centre, on the terrain) read one 16-bit float step apart in some
    frames (frames 1, 4, and 10 of the first eleven in run A), not the same frames in both
    runs; temperature and class do not change. The whole set flips together, so it is a
    change of the view or the scene in that frame, not per-pixel noise.
- Third Play-in-Editor run (2026-11-12, after the race fix; 46 tests passed): two 60-frame
  static recordings and two sequence recordings. The 8.7 Hz sensor's files and every
  display PNG are byte-identical between runs; the race is gone. What remains is the range
  flip above, and only that: on the 30 Hz sensor, 6 of 60 static frames and 25 of 150
  sequence frames differ, each in 3 to 9 pixels, in the range channel only, by one 16-bit
  step (8 mm at 14 m, 12.5 cm at 190 m). In the static recordings the same 9 pixels flip
  together. Cause not yet identified.
- With the world's clock nearly stopped (`slomo 0.0001`, two 60-frame static recordings)
  the same 9 pixels still flip, in 3 and 4 of the first 17 frames checked, in different
  frames in each run. Content animated by the world's time (wind, material time) is ruled
  out; the change comes from the rendering itself. Carried to checkpoint 4, which changes
  the range channel's precision.

Verify: an authored sequence renders to disk at 30 Hz with the beauty view on and off;
the determinism test passes and fails when a deliberately non-deterministic input is added
(for example a wall-clock offset), then reverted.

Verified 2026-11-12 (46 tests passed; committed as `f811393`): a 5 s sequence moving a
sensor rendered 150 frames of the 30 Hz sensor and 44 of an 8.7 Hz sensor, none dropped,
in 2.7 to 2.8 s with the beauty view on and 2.4 s with it off at Standard fidelity (the
supersample factor was applied and restored); `IR.Record Stop` ended a recording early.
The determinism test was not run against a deliberate wall-clock input; it did fail on a
real difference before it passed (the test profile's generated name, written into
`frames.csv`), which is the failure it exists to catch. Open: the range flips above.

### Checkpoint 4: Range precision

- Spike: the stage 1 material is the last post-process pass (anti-aliasing is off), so it
  writes into the scene capture's target directly (`AcceptOverrideIfLastPass`,
  `PostProcessing.cpp`); confirm that a 32-bit float target then holds range at 32-bit
  precision, by the functional tests below.
- The signal target becomes RGBA 32-bit float (`RTF_RGBA32f`). The class lookup stays
  16-bit float, so offsets keep their documented precision; range, computed in the shader,
  keeps 32-bit precision.
- `SlantRange` and `FarRange` check range within 1e-5 of the range or 2 mm (section 2
  item 7) instead of one 16-bit step, log the largest relative error, and `FarRange` adds
  30 km and 50 km.
- Cost: the signal target doubles from 8 to 16 bytes per render pixel (96 to 192 MB at the
  12-megapixel cap). Measured with `IR.Benchmark Presets` before and after.
- Determinism: repeat the checkpoint 3 Play-in-Editor recordings; record whether the range
  flips remain and their size at 32-bit precision.

Spike result (first gate run, 2026-11-12): 32-bit precision reaches the target. Largest
relative error 1.6e-6 at 2 km, 2.6e-6 at 20 km, 2.0e-6 at 30 km, and 1.2e-6 at 50 km
(a 16-bit target allowed up to 8e-4). At short range the depth reads about 0.8 mm short
whatever the distance (mean ratio 0.999922 at 10 m in both zooms, 0.999984 at 50 m,
0.999999 at 600 m), which a purely relative 1e-5 rejects at 10 and 50 m; the requirement
gained a 2 mm floor. The offset's cause is not identified (`backlog.md`).

Verify: the gate passes with the tighter range checks; the benchmark's GPU time and
texture memory before and after are recorded in `design.md` section 10.1; two recordings of
the same sequence are compared byte for byte.

Verified 2026-11-12 (46 tests passed):

- Range errors as in the spike result above, all within the requirement.
- Benchmark (`design.md` section 10.1): texture memory grows by exactly the doubled signal
  target (93 MB at the 11.8-megapixel cap); median GPU time by up to 1.1 ms at 5.24 render
  megapixels; NFR-3 unaffected.
- Determinism: two 60-frame recordings of the static view of checkpoint 3, in one
  Play-in-Editor session, are byte-identical in every PNG, EXR, and `frames.csv` of both
  sensors. With the 16-bit target the same comparison differed in 6 of 60 frames of the
  640×512 sensor (the range flips of checkpoint 3); they are gone at 32-bit precision. The
  mechanism of the flips is not identified; the evidence is one pair of 60-frame runs, and
  the checkpoint 6 acceptance renders a take twice again.

### Checkpoint 5: Encoding

- `UIRSensorLocalSettings` (encoder executable, default `ffmpeg` on `PATH`) and the
  argument templates on `UIRSensorSettings` (H.264 default, H.265 and lossless FFV1
  presets).
- After a recording, the encoder runs per sensor on the display sequence; its exit code and
  output are logged and recorded in the manifest. A missing encoder is a warning, not a
  failure: the image sequences are the primary output.
- Unit tests of the template expansion.

- As built: `FIREncoding` (`IREncoding.h`): presets `H264` (default), `H265`, `FFV1`
  (lossless grey, `.mkv`, since MP4 cannot hold FFV1), `Custom`, and `Off` on
  `UIRSensorSettings::EncodePreset`; `UIRSensorLocalSettings::EncoderExecutable` (default
  `ffmpeg`, looked up on `PATH`). Encoding runs on a background thread when a render-mode
  recording ends (`FIRRecordOptions::bEncode`, console `Encode=0|1`), and adds an `encoder`
  object and per-sensor `encoding` objects to `manifest.json`. `IR.Encode [<SessionFolder>]`
  encodes a session again, the newest by default. A sensor whose frame indices have a gap
  (live captures only) is skipped and recorded as such. Tests:
  `InfraredSensor.Encoding.Presets`, `.Expand`, `.FrameList`, `.Resolve`, `.Manifest`. The
  determinism test turns encoding off (it deletes its sessions at once, and the gate does
  not assume an encoder).

Verify: an MP4 is produced from a recording (reference machine: ffmpeg 7.1.1, essentials
build, on `PATH`); a missing encoder leaves the image sequences and logs the reason.

Verified 2026-11-12 (51 tests passed; ffmpeg found on `PATH` through the Chocolatey shim
`C:\ProgramData\chocolatey\bin\ffmpeg.exe`): a 5 s sequence recording encoded in the
background in about 1 s per sensor, and the manifest recorded both encodings. Checked with
ffprobe: H.264 MP4, 640×512 at 30/1 with 150 frames and 160×120 at 87/10 (8.7 Hz) with
44 frames, matching `frames.csv`. The FFV1 preset gave grey `.mkv` files whose decoded frames
equal the display PNGs pixel for pixel (all 44 of the 8.7 Hz sensor; first and last of the
30 Hz sensor). With `EncoderExecutable` set to a missing name, one warning was logged, the
image sequences were kept, and the manifest recorded `no-encoder` for each sensor. The
executable is now reported with forward slashes (the first runs showed
`C:\ProgramData\chocolatey\bin/ffmpeg.exe`, from joining a Windows `PATH` entry).
`IR.Encode` re-encoded a live capture (contiguous frames 238 to 266 and 820 to 920, so
nothing was skipped) and, with no argument, the newest session.

Each encode opened a console window. `FPlatformProcess::ExecProcess` starts a program
detached, without a console (`DETACHED_PROCESS`); the Chocolatey shim then starts the real
ffmpeg, which, having no console to inherit, opens a visible one. The encoder now starts
through `FPlatformProcess::CreateProc`, neither detached nor shown, so it gets a hidden
console that the shim's child inherits; the arguments start with `-nostdin`, since no
console input is given.

### Checkpoint 6: Acceptance and sign-off

- A Take Recorder take of a live flight renders in render mode to a 30 Hz PNG, EXR, and
  CSV sequence with a manifest; rendered twice, the radiometric frames are identical.
- The display sequence encodes to MP4.
- A 60-second, 30 Hz H30T recording at Standard fidelity, with the beauty view disabled,
  finishes in at most 6 minutes (NFR-3), read from its manifest.
- Documentation: `design.md` sections 5, 6, 8.1, 14, and 15; `asset-reference.md`;
  `requirements.md`; `README.md`; this plan's sign-off.

Found while preparing the acceptance: Take Recorder records actors as spawnables by default,
and the recorder gathered sensors before creating its sequence player, so a spawned replay
sensor would not have been recorded. The recorder now places the sequence on its first frame
first (`design.md` section 6.2). The recording workflow is in `asset-reference.md` section
6.1.

Procedure (Play-in-Editor, level with the sensors and an environment):

1. Take: record a live flight of a sensor rig with Take Recorder (`asset-reference.md`
   section 6.1), changing at least one sensor property during it (zoom or palette).
2. Render it twice: `IR.Record <take>` twice in one session, with the H.264 preset.
   Compared by file: every EXR, PNG, and `frames.csv` identical; frame indices from 0 at
   30 Hz; the MP4 present, with the frame count of `frames.csv`.
3. Throughput: one sensor set to the `ZenmuseH30T` preset (1280×1024, 30 Hz), and
   `IR.Record Frames=1800 Fidelity=Standard BeautyView=0` (60 s at 30 Hz), or a 60 s take.
   NFR-3 is met when `wall_clock_s` in the manifest is at most 360 (it excludes the
   warm-up). The session takes several gigabytes on disk.

Verified 2026-11-12 (gate run `20261112-193918`, 51 tests passed, with the recorder change
above): section 7.

## 5. Scope boundaries

Out of scope: recording in packaged builds, live encoding and streaming, the Movie Render
Queue adapter (all `backlog.md`); the noise-free temperature channel (section 2 item 1);
cross-GPU tolerance (section 2 item 5); image baselines across commits (`backlog.md`).

## 6. Status

| Checkpoint | Status |
| --- | --- |
| 1. Fixed-step clock and spikes | Done |
| 2. Disk sink and outputs | Done |
| 3. Recorder (render mode) | Done |
| 4. Range precision | Done |
| 5. Encoding | Done |
| 6. Acceptance and sign-off | Done |

## 7. Phase 5 sign-off (2026-11-12)

Acceptance criteria from `requirements.md` section 4.5, each with its evidence. The take,
`TestTake`, is a 25 s Take Recorder take of a `DefaultPawn` rig carrying a `ZenmuseH30T`
sensor, flown in Play-in-Editor in `L_InfraredTest` and recorded as a spawnable, with zoom
and level changed during the flight (`asset-reference.md` section 6.1).

| Criterion | Evidence | Result |
| --- | --- | --- |
| A Take Recorder take of a live flight replays in render mode and produces a 30 Hz PNG, EXR, and CSV sequence plus a session manifest | Sessions `20261112-225632_TestTake` and `20261112-230406_TestTake`: the replayed rig's sensor wrote 750 frames at 30 Hz (frame indices 0 to 749, simulation time n / 30), none dropped, with 649 distinct positions, and the field of view (16.8° to 36°) and level (-0.44 to 1.0) changing as flown; manifests `complete`, `fixed-step`, source the take's path | Met |
| Rendering the same take twice produces identical radiometric frames; the gate's determinism test passes | The replayed sensor's 750 EXR files, 750 PNG files, and `frames.csv` are byte-identical between the two renders; so are the 436 files of each of the two `Lepton35` sensors, and every sensor's `frames.csv`. `InfraredSensor.Functional.Determinism` passes in the gate | Met |
| The display sequence encodes to MP4 through the configured encoder | Each render encoded every sensor in the background (ffmpeg 7.1.1 from `PATH`); the rig's H.264 MP4 is 1280×1024 at 30/1 with 750 frames (ffprobe), the same size in both renders. FFV1 output equals the PNGs pixel for pixel (checkpoint 5) | Met |
| Render throughput for the H30T sensor preset at Standard fidelity meets NFR-3 | `20261112-231331_Record`: 1800 frames of the H30T at `k = 2` (60 s at 30 Hz), beauty view off, with two `Lepton35` sensors also recorded, in 214.6 s of wall-clock time (limit 360 s): 8.4 output steps per second against the required 5 (`design.md` section 10.1) | Met |

Defects and limits found in Phase 5, each fixed or recorded:

- A reused read-back slot could be written with the previous frame (checkpoint 3; slots
  now pass through a queued state).
- Frames in which the play world did not tick consumed steps (checkpoint 3; the recorder
  counts its own steps).
- The 16-bit signal target spaced ranges 16 m apart at 20 to 32 km and flipped a few range
  values by one step between runs (checkpoint 4; the target is 32-bit, NFR-2 gained a
  precision clause). An unexplained 0.8 mm short-range depth offset is in `backlog.md`.
- The encoder opened console windows when started through a launcher such as the
  Chocolatey ffmpeg shim (checkpoint 5; it now starts with a hidden console).
- Sensors spawned by a take were not recorded (checkpoint 6; the recorder places the
  sequence before gathering sensors).
- The first render of the acceptance take recorded an extra, stale sensor component on the
  replayed copy after the rig's Blueprint was recompiled; the second render did not
  (`asset-reference.md` section 6.1). The comparison above is between the replayed rig's
  sensor in both renders.

Carried forward (`backlog.md`): cross-GPU tolerance (NFR-7, second half), recording in
packaged builds, live encoding and streaming, the Movie Render Queue adapter, the noise-free
temperature channel, and the short-range depth offset.
