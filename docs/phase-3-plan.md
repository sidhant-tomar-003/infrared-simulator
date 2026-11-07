# Phase 3 Implementation Plan: Pipeline Refactor and Runtime Control

Companion to `requirements.md` (section 5, Phase 3; acceptance criteria in section 4.3) and
`design.md`. This plan is the build order for Phase 3, divided into checkpoints. Each
checkpoint ends at a point where the editor target is built, the unit tests are run, and
the behaviour is verified in the editor before the work is committed.

## 1. Scope

In scope (`requirements.md` section 5, Phase 3):

- Capture configuration: trimmed show flags, fixed exposure, per-sensor runtime render
  targets.
- Benchmark mode and a committed benchmark map.
- Two-stage pipeline: stage 1 signal (stencil provider) and stage 2 sensor (detector
  integration, deterministic NETD noise in kelvin, display mapping, palette).
- Sensor component, world environment actor, world and sensor parameter split, multiple
  sensors.
- Simulation clock (realtime mode) and capture on sensor frame ticks.
- Public runtime control API, Sequencer-animatable parameters, default input bindings.
- Sensor and fidelity presets, the render-pixel cap, and the shared settings class.
- Housekeeping: 640×512 default, scenario DataTable rename, removal of the shared
  render-target asset.

Out of scope: the engine-backed gate (Phase 4), fixed-step time and the disk sink
(Phase 5), the material-authored and zero-touch providers (Phase 6), radiometry and time of
day (Phase 7), and the Phase 8 sensor effects. Provider modes 1 and 2 keep their luminance
fallback until Phase 6.

## 2. Checkpoints

### Checkpoint 1: Pure helpers and unit tests

No change to runtime behaviour. Establishes the tested math that later checkpoints use.

- `IRCommon.ush` and its C++ mirror: PCG hash, uniform values in [0, 1), Box-Muller
  Gaussian pair.
- Pure helpers: frame index from simulation time and frame rate; detector-integration
  index and weights for a `k x k` block; parameter range clamping; render-pixel cap
  (largest `k` within a pixel budget).
- Unit tests (`InfraredSensor.Noise.*`, `InfraredSensor.Integration.*`,
  `InfraredSensor.Clock.*`, `InfraredSensor.Params.*`): hash determinism and spread,
  Gaussian mean and standard deviation over a large sample, frame-index boundaries, block
  coverage, clamping, and cap selection.

Verify: the editor target compiles; all `InfraredSensor.*` tests pass.

### Checkpoint 2: Capture configuration and baseline benchmark

- `AInfraredSensor` capture: trimmed show flags (lighting, shadows, Lumen, ambient
  occlusion, reflections, fog and volumetrics, bloom, motion blur, depth of field, eye
  adaptation, lens effects, vignette off), fixed exposure, bloom off. (Scene-texture extent
  exclusion is not available in UE 5.5; see `design.md` section 2.2.) A `bTrimCapture`
  property allows comparison with the
  untrimmed capture.
- Default detector resolution 640×512.
- Benchmark runner: a console command (`IR.Benchmark`) that sweeps detector resolutions
  with the capture trimmed and untrimmed, orbits the sensor on a fixed path, discards
  warm-up frames, and writes per-frame GPU, game-thread, and render-thread times to CSV
  under `Saved/IRBenchmarks/`.
- Benchmark map `Plugins/InfraredSensor/Content/Maps/IRBenchmark`, authored in the editor
  from engine content only (no Fab or Marketplace assets, which carry redistribution
  limits): a ground plane, simple shapes tagged with the forest classes, and one sensor.

Verify: the stencil look is unchanged with the trimmed capture; the benchmark writes its
CSV; the measured baseline (trimmed against untrimmed) is recorded in `design.md` section
10.1.

### Checkpoint 3: Two-stage pipeline and simulation clock

The largest checkpoint; still inside `AInfraredSensor`.

- `UIRSimClockSubsystem`: simulation time (world time, double precision) and per-sensor
  frame index. The sensor captures with `CaptureScene()` only when its frame index
  advances (`bCaptureEveryFrame` off) and holds its last frame otherwise.
- Stage 1: `M_IRSignal` (Post Process, Replacing the Tonemapper) calling `IRSignal.ush`;
  the capture uses `SCS_FinalColorHDR` into `RT_Signal` (RGBA 16-bit float, detector
  resolution times `k`): R delta-T, G class ID, B range (alpha unused, `design.md`
  section 3.1). Stencil values at or beyond the class count read the background class.
- Stage 2: `M_IRSensorStage`, drawn with `DrawMaterialToRenderTarget`, calling
  `IRSensor.ush`: `k x k` integration, Gaussian noise with NETD in kelvin seeded by detector,
  frame index, and seed, then the interim mapping, grade, and palette. Two outputs:
  `RT_Radiometric` (32-bit float, kelvin) and `RT_Display` (16-bit float, as in Phase 2;
  8-bit on disk in Phase 5). One material with an `OutputMode` parameter, two dynamic
  instances per sensor.
- Unit-tested mirrors of the new shader math: `FIRGeometry::SlantRangeMeters`
  (`InfraredSensor.Geometry.SlantRange`) and `FIRDisplay::DisplayValue`
  (`InfraredSensor.Display.Mapping`).
- The benchmark forces a sensor frame on every engine tick
  (`AInfraredSensor::SetRenderEveryTick`), so its figures stay comparable with the
  Checkpoint 2 baseline.
- `SupersampleFactor` (`k`) and `FrameRateHz` properties; `NETD` becomes kelvin (default
  0.05 K); `NoiseSeed`.
- `M_IRPostProcess` and `IRPostProcess.ush` are retired.

Verify: at `k = 1` the stencil reading matches Checkpoint 2; `k = 2` reduces edge aliasing
without changing a uniform surface's level; noise is static when the frame index is held
and changes on each sensor frame; the image updates at 30 Hz with the render rate above 30.
The signal precision check against `design.md` section 3.1 needs the target read back on
the CPU, so it moves to the Phase 4 functional tests (`design.md` section 14).

### Checkpoint 4: Sensor component, environment, and multiple sensors

- `UIRSensorComponent` takes over the sensor logic; `AInfraredSensor` becomes a wrapper.
- `AIRThermalEnvironment`: ambient, scenario profile, the shared class lookup texture, and
  `MPC_IRWorld` (renamed from `MPC_IRSensor`, narrowed to world parameters). Sensor
  parameters move to each sensor's dynamic material instances.
- `IIRFrameSink` and the display sink; `WBP_IRDisplay` binds to a sensor's display target.
- Asset housekeeping: `ScenarioForest` renamed `DT_Scenario_Forest`; `RT_IRSensor`
  removed.

- As built, also: the sensor ticks in `TG_PostUpdateWork` (final pose of the frame) and the
  environment in `TG_PrePhysics`; default asset references are set in C++; the display
  widget finds its sensor by actor tag and offers nearest or bilinear upscaling (FR-25,
  `IRDisplay.ush`, unit test `InfraredSensor.Display.NearestSample`); the benchmark acts on
  the first sensor component.

Verify: two sensors in one world with different palettes, NETD, and detector formats
render at the same time; clearing the environment's scenario profile during play switches
both to the luminance fallback (ambient changes show only in the radiometric output, which
becomes inspectable with the disk sink in Phase 5); the placed actors in the demo and
benchmark maps are set up again (their earlier property values reset when the properties
move to the component).

### Checkpoint 5: Runtime control, presets, and input

- Validated setters for every sensor and world parameter (`BlueprintCallable`,
  `BlueprintSetter`), `BlueprintPure` getters, an `OnSettingsChanged` event, and `Interp`
  on the properties.
- `FIRSensorPresetRow`, `Data/Sensors/SensorPresets.csv`, `Sensors/DT_SensorPresets`
  (Lepton 3.5, Boson+ 640, Zenmuse H30T); fidelity presets (Preview, Standard, Reference);
  the render-pixel cap.
- `UIRSensorSettings` (shared settings: render-pixel cap, default presets).
- Enhanced Input: `Input/IMC_IRSensorDefault`, its input actions, and a binding helper for
  the active sensor.

Built in two parts, each with its own build check:

- **5A:** setters, getters, `OnSettingsChanged`, `Interp`, the `EIRPalette` enum, sensor and
  fidelity presets, the render-pixel cap, and `UIRSensorSettings`. Unit tests
  `InfraredSensor.Params.Setters`, `InfraredSensor.Presets.Fidelity`, and
  `InfraredSensor.Presets.Csv` (the CSV parses, every row is in range and cites a source,
  and the component defaults equal the default preset).
- **5B:** Enhanced Input assets (`asset-reference.md` section 4.2) and the binding helper
  `UIRSensorInputComponent`; unit test `InfraredSensor.Input.Steps`.

Verify: every listed parameter changes at runtime through the bindings and through a
Blueprint call; out-of-range values clamp; switching presets changes detector format,
frame rate, NETD, and FOV; the cap lowers `k` for the H30T at Reference fidelity.

### Checkpoint 6: Preset benchmark and Phase 3 sign-off

- The benchmark sweeps sensor presets against fidelity presets.
- Measured figures replace the provisional ones in `design.md` section 10.1; NFR-3 is
  checked against them.
- `asset-reference.md` records every new or changed asset; `design.md` status markers are
  updated to Built.
- Acceptance criteria (`requirements.md` section 4.3) are checked one by one.

Verify: the benchmark CSV for all preset combinations; the acceptance checklist.

## 3. Verification items carried into the checkpoints

These depend on engine behaviour that is confirmed only by building and running:

- Custom Stencil remains readable at the Replacing the Tonemapper location (Checkpoint 3).
- `SCS_FinalColorHDR` with a Replacing the Tonemapper material writes linear values to the
  float target without further encoding (Checkpoint 3). From the UE 5.5 source the material
  does run at this location with this source; the values are checked in the build.
- Post-process materials need a persistent view state once capture every frame is off
  (found at the Checkpoint 3 build; `bAlwaysPersistRenderingState`, `design.md` section 2.2).
- The display target's alpha after `DrawMaterialToRenderTarget` (found at the Checkpoint 3
  build: 0, so widgets use `M_IRDisplayUI`).
- Render-thread ordering: `CaptureScene()` followed by `DrawMaterialToRenderTarget` in the
  same tick uses the new capture (Checkpoint 3).
- Signal precision of the post-processing chain matches the 16-bit float figures
  (moved to the Phase 4 functional tests, which read targets back).
- The trimmed show-flag list keeps everything the signal needs (Checkpoint 2).

## 4. Asset and licensing note

Committed maps and assets use engine content or assets made for this project. Assets from
Fab or other marketplaces stay in the untracked local demo map, because their licences
restrict redistribution.

## 5. Status

| Checkpoint | Status |
| --- | --- |
| 1. Pure helpers and unit tests | Done |
| 2. Capture configuration and baseline benchmark | Done |
| 3. Two-stage pipeline and simulation clock | Done |
| 4. Sensor component, environment, and multiple sensors | Done |
| 5. Runtime control, presets, and input | Done |
| 6. Preset benchmark and Phase 3 sign-off | Done (2026-11-01) |

## 6. Phase 3 sign-off (2026-11-01)

Acceptance criteria from `requirements.md` section 4.3, each with its evidence:

| Criterion | Evidence | Result |
| --- | --- | --- |
| Two sensors with different palettes, NETD, and detector formats render at the same time, each to its own target | Checkpoint 4: SensorA (640×512, white-hot) and SensorB (320×256, black-hot, NETD 1.0) side by side in `L_InfraredTest`; clearing the scenario profile switched both | Met |
| At `k = 1` the stencil reading matches Phase 2; increasing `k` reduces aliasing without changing a uniform surface's mean | Checkpoint 3: `k = 1` matched the checkpoint 2 image in both palettes; `k = 2` smoothed edges with flat surfaces unchanged, by eye | Met by inspection; the numeric mean check is a Phase 4 functional test (it needs a read-back) |
| Temporal noise is identical for an identical frame index and seed, and its statistics hold at 1280×1024 after one hour | Unit tests `Noise.PcgReference`, `Noise.Determinism`, `Noise.Gaussian`, `Noise.HighCoordinateResolution` on the C++ that `IRCommon.ush` mirrors; checkpoint 3: grain frozen while paused, changing every sensor frame | Met; GPU-side identity is the Phase 4 determinism functional test |
| Each sensor captures only when its frame index advances | Unit test `Clock.FrameIndex`; checkpoint 3: at 1 Hz the image stepped once a second and held between | Met |
| All sensor parameters change at runtime through the API and the default bindings; out-of-range values are clamped | Unit test `Params.Setters`; checkpoint 5A: Blueprint calls (zoom clamped to 10, preset applied, palette toggled, `OnSettingsChanged` once per change); checkpoint 5B: default keys for zoom, gain, level, palette, provider, and active sensor | Met; parameters outside the FR-29 live set (resolution, `k`, frame rate, NETD, seed, BaseFOV, trim) are API and preset only, and the gain-control toggle arrives with gain control in Phase 8 |
| The benchmark writes its CSV, and measured figures replace the provisional ones | Runs `IRBenchmark_20261101-221120` and `-221226`; `design.md` section 10.1 | Met; NFR-3 met in the light benchmark scene (`design.md` section 10.1) |

Carried forward:

- Phase 4 functional tests: signal precision ramp, mean under `k`, GPU determinism. (Done:
  `phase-4-plan.md` section 7.)
- Phase 5: Sequencer write-through for every animatable property; recording with the beauty
  view disabled.
- `backlog.md`: the untrimmed capture cost change, and video memory including scene
  textures.
