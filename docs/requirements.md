# Requirements

## 1. Overview

The `InfraredSensor` plugin simulates a long-wave infrared (LWIR, 8 to 14 µm) thermal
sensor in Unreal Engine 5.5 or newer. It converts a rendered scene and its depth into a
thermal image that behaves like a real uncooled microbolometer camera: objects read by
apparent temperature, distant features wash toward the atmospheric path radiance, and
the image carries parameterized sensor artefacts (noise, blur, limited range, detector
response).

The simulator runs in two modes:

- **Live.** Interactive preview at a reduced fidelity, for flying, framing, and tuning
  parameters.
- **Recorded.** Replay of a recorded or authored flight, rendered at fixed simulation time
  steps independent of real-time performance, at full fidelity, to display video and
  radiometric data with per-frame metadata.

### 1.1 Use cases

- **UAV wildfire detection.** Hot pixels and heat gradients against a cool canopy from
  altitude, including fires smaller than one detector footprint.
- **Wildlife survey.** Warm bodies against a cooler background.
- **Sensor prototyping.** Two or more sensors with different specifications observe the
  same scene at the same time, for example a low-cost short-range sensor and a high-end
  long-range sensor.
- **Dataset generation.** Recorded sequences with per-frame sensor pose, sensor settings,
  radiometric values, and per-pixel class labels, usable for detection research.

### 1.2 Reference sensors

Fidelity targets and default parameters are anchored to production uncooled LWIR cameras:

| Sensor | Format | Pixel pitch | Frame rate | Thermal sensitivity | Horizontal FOV |
| --- | --- | --- | --- | --- | --- |
| Teledyne FLIR Lepton 3.5 | 160×120 | 12 µm | 8.7 Hz | <50 mK | 57° |
| Teledyne FLIR Boson+ 640 | 640×512 | 12 µm | 60 Hz (30 Hz selectable) | <20 to <50 mK by grade | 8° to 95° by lens |
| DJI Zenmuse H30T (thermal) | 1280×1024 | 12 µm | 30 Hz | ≤50 mK at f/1.0 | about 36° (45.2° diagonal) |

Microbolometer response is limited by a thermal time constant of 8 to 12 ms, and
operation far above 30 frames per second offers little benefit for uncooled detectors.
The simulator therefore targets detector formats up to 1280×1024 and sensor frame rates
up to 30 Hz by default; 60 Hz is permitted.

### 1.3 Reference hardware

Performance requirements are stated against a development laptop: AMD Ryzen 7 7840HS
with an NVIDIA GeForce RTX 4060 Laptop GPU (8 GB). The laptop GPU's power limit varies by
laptop model, so measured figures record the power mode used.

## 2. Functional requirements

### 2.1 Sensor and capture

- **FR-1 (sensor component).** The sensor is a reusable component that attaches to any
  rig, including a UAV pawn, with an actor wrapper for direct placement in a level.
- **FR-2 (detector format).** Detector resolution is a parameter (default 640×512). No
  resolution constant appears in the model.
- **FR-3 (zoom).** Field of view follows `FOV = BaseFOV / Zoom` over a parameterized zoom
  range of at least 1x to 10x. `BaseFOV` is the horizontal field of view, matching lens
  datasheets.
- **FR-4 (multiple sensors).** Any number of sensors operate in one world at the same
  time, each with independent parameters, render targets, and outputs. World conditions
  (ambient, scenario, time of day, sun, cloud) are shared by all sensors.
- **FR-5 (detector integration).** The scene is rendered at `k` times the detector
  resolution (supersample factor `k >= 1`, a parameter) and integrated over each detector
  footprint before sensor effects apply, so sub-detector features contribute in
  proportion to their area. Once the radiometric model exists (FR-12), integration is
  performed on radiance, which reproduces the dominance of small hot targets in a mixed
  pixel.
- **FR-6 (sensor frame rate).** Each sensor produces frames at its own frame rate (a
  parameter, default 30 Hz), independent of the engine render rate. Between sensor frames
  the output holds the last frame.

### 2.2 Thermal signal (temperature providers)

The scene signal is a per-pixel apparent temperature produced by a pluggable provider.
Downstream stages do not depend on which provider produced the value.

- **FR-7 (stencil-class provider, default).** Surfaces tagged with a Custom Stencil class
  map through a lookup table to an apparent temperature offset from ambient and an
  emissivity. Untagged surfaces read class 0.
- **FR-8 (scenario profiles).** The class lookup table is grouped into selectable scenario
  profiles, authored as committed CSV and imported into DataTables. Each profile defines
  the default background class 0. Classes 4 (warm body) and 5 (hotspot / fire) keep stable
  IDs across profiles. Profiles are swappable at runtime. The forest / wildland profile is
  shipped. The urban / earthquake relief and flood / sea rescue profiles remain required
  and are authored after the radiometry and time-of-day phase, when class values can be
  tuned against physical parameters and test maps.
- **FR-9 (material-authored provider).** Materials that opt in author their own
  temperature through a shared material function and a global thermal-mode switch, giving
  per-material detail within one mesh (for example bark and leaves). Authored surfaces
  override the stencil class per pixel. Authored materials are not required to keep their
  normal appearance in the beauty view while thermal mode is active; a dual-appearance
  shading-model switch is deferred.
- **FR-10 (zero-touch fallback).** With no tagging or authoring, a coarse apparent
  temperature is derived from the GBuffer so the sensor produces output on an untouched
  scene. Lowest fidelity.
- **FR-11 (ambient).** Ambient temperature is a single world parameter. Class and material
  temperatures are expressed relative to it, so changing ambient shifts the whole scene
  coherently.

### 2.3 Radiometry, range, and time of day

- **FR-12 (radiance).** Apparent temperature converts to in-band radiance with a
  Stefan-Boltzmann broadband approximation (`L proportional to emissivity * T^4`), with an
  optional linearization around ambient. Radiometric math uses Kelvin.
- **FR-13 (range-agnostic atmosphere and fidelity falloff).** Distance effects use scene
  depth and sensor range parameters, never fixed distances:
  - atmospheric transmittance `tau(d) = exp(-beta * d)` blends object radiance toward a
    path radiance as range grows;
  - contrast loss, noise growth, and blur growth scale with `d / R_ref`, where `R_ref` is a
    characteristic sensor range;
  - the same model represents a sensor that loses usable fidelity past about ten metres
    and one usable to kilometres, through `beta` and `R_ref` alone.
- **FR-14 (solar loading).** Directional solar heating
  `dT_solar = S * k_solar_class * max(0, dot(N, L_sun))` applies on top of the base
  apparent temperature, producing sun-versus-shade differential and sun-baked false
  hotspots, with thermal crossover as `S` approaches 0.
- **FR-15 (diurnal thermal lag).** Thermal inertia is modeled analytically (stateless) as a
  per-class phase lag and amplitude derived from a thermal-mass parameter.
- **FR-16 (time of day).** One time-of-day control drives ambient temperature and solar
  intensity together. Time of day is driven by simulation time (FR-31), never by the wall
  clock.
- **FR-17 (cloud cover).** One cloud-cover parameter in [0, 1] scales both solar terms by
  `f_cloud = 1 - CloudCover`. It can later be split into current versus accumulated
  cloudiness.

### 2.4 Sensor effects

- **FR-18 (temporal noise).** Temporal noise is specified as NETD in Kelvin (the standard
  deviation of the temporal noise expressed as temperature), with one sample per detector
  per sensor frame. Noise is deterministic for a given detector, frame index, and seed.
- **FR-19 (fixed-pattern noise).** Per-detector offset and gain variation, static or slowly
  drifting. Drift is driven by simulation time.
- **FR-20 (optical blur).** An MTF-style Gaussian blur with radius in texel or angular units,
  growing with range per FR-13.
- **FR-21 (detector response).** An optional first-order detector response with a thermal
  time constant (8 to 12 ms class) produces motion smear. It is computed from the
  simulation time step, never from the render frame time.
- **FR-22 (artefacts).** Dead and hot pixels and vignetting, each toggleable.

### 2.5 Display mapping

- **FR-23 (gain control).** Automatic gain control maps the frame's signal range to display
  0..1, with manual gain and level override. Any temporal smoothing is time-step aware.
- **FR-24 (palettes).** White-hot, black-hot, and at least one false-colour ramp (for
  example ironbow), switchable at runtime.
- **FR-25 (display).** Each sensor's output can be shown in a UI widget, upscaled from
  detector resolution with a selectable filter (nearest or bilinear).

### 2.6 Runtime control

- **FR-26 (runtime parameters).** Every sensor parameter (zoom, palette, gain, level, gain
  control mode, NETD, provider mode, detector format, supersample factor, frame rate, and
  the rest) and every world parameter is changeable at runtime and takes effect on the next
  sensor frame.
- **FR-27 (control API).** Changes go through a public, validated API callable from C++ and
  Blueprint (UI widgets, controllers, level scripts). Values are clamped to their
  documented ranges at runtime, not only in the editor user interface.
- **FR-28 (parameter scope).** World parameters are set in one world-level place and shared
  by all sensors. Sensor parameters are per sensor. This supersedes the earlier
  requirement that all runtime parameters live in a single Material Parameter Collection.
- **FR-29 (live input).** Default, rebindable input bindings exist for live use: zoom,
  palette cycle, gain and level, gain-control toggle, provider cycle, active-sensor cycle,
  and recording start and stop. Bindings are optional; the API works without them.
- **FR-30 (animatable parameters).** Sensor and world parameters are animatable in
  Sequencer, so recorded and authored sequences reproduce parameter changes.

### 2.7 Time and determinism

- **FR-31 (simulation clock).** A simulation clock provides simulation time and a frame
  index per sensor. All time-dependent behaviour reads this clock.
- **FR-32 (time modes).** In realtime mode (live), simulation time follows engine time. In
  fixed-step mode (recording), each engine tick advances simulation time by exactly one
  output frame interval, independent of how long the frame takes to render.

### 2.8 Recording and replay

- **FR-33 (replay format).** Flights replay from Level Sequences, either authored in
  Sequencer or recorded from a live session with Take Recorder (rig pose, sensor pose, and
  animated parameters).
- **FR-34 (render mode).** A render mode replays a sequence in fixed-step time at a chosen
  fidelity preset, writes every sensor frame to disk, and can disable beauty-view world
  rendering to dedicate the GPU to the sensors. Warm-up frames precede the first written
  frame.
- **FR-35 (outputs).** For each sensor and frame:
  - a display frame: 8-bit PNG, palette applied, at detector resolution;
  - a radiometric frame: 32-bit float EXR with apparent temperature in Kelvin and the
    per-pixel class ID;
  - a metadata row in a per-sensor CSV: frame index, simulation time, sensor world pose,
    field of view, detector format, supersample factor, frame rate, provider, profile,
    ambient, NETD, gain, level, palette, and seed;
  - per session, a manifest recording the plugin version, engine version, presets,
    sequence, and settings.
- **FR-36 (encoding).** Display frames can be encoded to video (H.264 or H.265 MP4, or a
  lossless codec) with an external encoder (ffmpeg) configured in plugin settings. Image
  sequences remain the primary, lossless output.
- **FR-37 (live capture).** Live mode can also write frames to disk on the realtime clock
  for quick captures. Such output is not guaranteed to be frame-accurate.

### 2.9 Presets and configuration

- **FR-38 (sensor presets).** Sensor presets (detector format, pixel pitch, frame rate,
  NETD, horizontal FOV) are committed text (CSV imported into a DataTable) derived from
  the reference sensor datasheets, with the source recorded per row.
- **FR-39 (fidelity presets).** Named fidelity presets set the supersample factor and
  capture options independently of the sensor preset: Preview (`k = 1`), Standard
  (`k = 2`), and Reference (`k = 4`).
- **FR-40 (settings).** Plugin settings use the engine configuration system. Shared project
  settings are committed text. Machine-specific values (for example the encoder executable
  path) are per-user settings outside version control. Scripts discover machine paths
  (for example the engine install) and accept environment-variable overrides. No
  repository-level environment files are used.

### 2.10 Benchmarking

- **FR-41 (benchmark mode).** A benchmark mode renders a fixed sequence in a committed
  benchmark map for each combination of sensor and fidelity preset, and logs per-frame GPU
  time, game-thread and render-thread time, and video memory to CSV. Performance figures
  in the documentation come from this mode.

## 3. Non-functional requirements

- **NFR-1 (resolution-agnostic).** All spatial math is expressed in normalized UV, texel,
  or angular units. Detector resolution and render resolution (`k` times detector) are
  separate; noise and other per-detector effects are computed on the detector grid. No
  pixel count appears as a constant.
- **NFR-2 (range-agnostic).** All distance math is expressed relative to sensor range
  parameters. No absolute distance is built in. Recorded range has an error of at most 1e-5
  of the range, or 2 mm where that is larger, at every distance up to the maximum range
  (60 km): its precision is relative, not a fixed step that grows with distance.
- **NFR-3 (performance).** On the reference hardware, with all implemented features
  active, in the committed benchmark map:
  - live: the Boson+ 640 sensor preset at Preview fidelity, with a 1080p beauty view,
    runs at 20 fps or more (target 30 fps);
  - recording: the H30T sensor preset at Standard fidelity renders at 5 frames per second
    or more of wall-clock throughput (a 60-second, 30 Hz clip in at most 6 minutes);
  - the sensor capture renders only what the signal requires;
  - video memory stays within 8 GB for every preset combination with the beauty view
    disabled; a render-pixel cap lowers `k` where a combination would exceed it.

  These figures are provisional until measured by the benchmark mode (FR-41); measured
  values are recorded in `design.md`.
- **NFR-4 (modularity and portability).** Shipped as a plugin that drops into any UE 5.5+
  project. The zero-touch provider guarantees output without scene authoring. Providers,
  sensor effects, clock modes, output sinks, and presets are extension points that change
  without modifying the others.
- **NFR-5 (code quality).** C++ follows Epic's coding standard, and math-bearing code is
  covered by automated tests.
- **NFR-6 (frame-rate independence).** The model output at a given simulation time does
  not depend on the render rate. Model code never reads the wall clock. Stateful effects
  use time-step-aware formulas.
- **NFR-7 (determinism).** A fixed-step render of the same sequence with the same presets
  and seed produces identical radiometric output on the same machine and build, and
  output within a documented tolerance across GPUs and drivers. (The cross-GPU tolerance
  is unmeasured until a second GPU is available; `backlog.md`.)
- **NFR-8 (text-first data and configuration).** The source of truth is C++ defaults and
  committed text (CSV, ini). Binary assets are kept thin and validated by load-and-assert
  tests. Machine-specific values are never committed.
- **NFR-9 (verification gate).** Every push that changes engine-relevant files passes an
  engine-backed gate (compile the editor target, run the unit tests, the load-and-assert
  asset tests, and the GPU functional tests) in addition to the engine-free
  continuous-integration checks, which every push passes.
- **NFR-10 (documentation).** The project is self-documenting. Each change lands with the
  matching updates to `design.md` and `asset-reference.md`, in the empirical register.

## 4. Acceptance criteria

### 4.1 Phase 1 (met)

- The sensor renders to a configurable-resolution render target and displays in a UI
  widget, upscaled, with no resolution constant in the math.
- Zoom changes FOV by the documented formula across a parameterized range.
- Output is monochrome thermal with a working white-hot / black-hot switch and basic
  grading.
- Temporal noise is present.

### 4.2 Phase 2 (met)

- Stencil-tagged surfaces read by class through the forest profile; untagged surfaces read
  as the background class; re-tagging a surface changes its reading.
- The class lookup packing is covered by unit tests.

### 4.3 Phase 3: pipeline refactor and runtime control

- Two sensors in one world with different palettes, NETD, and detector formats render at
  the same time, each to its own target.
- At `k = 1` the stencil reading matches the Phase 2 output; increasing `k` reduces
  aliasing without changing the mean signal of a uniform surface.
- Temporal noise is identical for an identical frame index and seed, and its statistics
  are unchanged at 1280×1024 after one hour of simulated time.
- Each sensor captures only when its frame index advances.
- All sensor parameters change at runtime through the API and the default input bindings;
  out-of-range values are clamped.
- The benchmark mode writes its CSV, and measured figures replace the provisional ones in
  `design.md`.

### 4.4 Phase 4: engine-backed verification gate

- A push that changes engine-relevant files is blocked by a compile error, a failing unit
  test, asset drift (any check of the Phase 4 asset tests), or a failing GPU functional
  test.
- A push from a clean tree passes, with the engine located without any committed
  machine-specific path.
- The gate refuses, listing the files, when engine-relevant paths have uncommitted or
  untracked changes or the pushed commit is not the one checked out, and stops before
  building when the editor has the project open.
- A documentation-only push runs the engine-free checks only.
- The deferred Phase 3 checks pass as functional tests: signal precision, the mean under
  `k`, and GPU determinism.

### 4.5 Phase 5: recording and replay

- A Take Recorder take of a live flight replays in render mode and produces a 30 Hz PNG,
  EXR, and CSV sequence plus a session manifest.
- Rendering the same take twice produces identical radiometric frames; the gate's
  determinism test passes.
- The display sequence encodes to MP4 through the configured encoder.
- Render throughput for the H30T sensor preset at Standard fidelity is measured and meets
  NFR-3.

## 5. Roadmap

Phases are ordered so each one produces something runnable.

### Phase 1: Capture and IR rendering (complete)

Scene capture to a configurable render target, zoom, IR post-process with palette and
grading, temporal noise, display widget, math unit tests.

### Phase 2: Stencil-class provider and forest profile (complete)

Stencil-class provider, the forest scenario profile as a CSV-backed DataTable, the class
lookup texture, and its unit tests. Closed early on 2026-10-20; the remaining providers and
the verification gate moved to Phases 4 and 6.

### Phase 3: Pipeline refactor and runtime control (complete)

- Capture configuration: trimmed show flags, fixed exposure, per-sensor runtime render
  targets.
- Benchmark mode and a committed benchmark map.
- Two-stage pipeline: stage 1 signal (stencil provider) and stage 2 sensor (detector
  integration, deterministic NETD noise in Kelvin, display mapping, palette).
- Sensor component, world environment actor, world and sensor parameter split, multiple
  sensors.
- Simulation clock (realtime mode) and capture on sensor frame ticks.
- Public runtime control API, Sequencer-animatable parameters, default input bindings.
- Sensor and fidelity presets.
- Housekeeping: 640×512 default, scenario DataTable rename to the `DT_` convention, removal
  of the shared render-target asset.

### Phase 4: Engine-backed verification gate (complete)

The `pre-push` gate: compile the editor target, run the unit tests, the load-and-assert
asset tests, and the GPU functional tests, whenever the pushed commits change
engine-relevant files. Engine discovery from the project's engine association. Plan:
`phase-4-plan.md`.

- Asset tests: the world collection's exact scalar names; each pipeline material's domain,
  blendable location or shading model, and every parameter name the C++ sets; collection
  references; the display material and widget; each DataTable against its CSV, field by
  field; input actions and the mapping context against the documented keys; every asset
  path the C++ references by default.
- GPU functional tests, with a read-back: class mapping and signal precision; the mean of a
  uniform surface under `k`; noise determinism and CPU and GPU noise parity; slant range;
  two sensors at once.

### Phase 5: Recording and replay (complete)

Fixed-step clock, render mode, disk sink (PNG, EXR, CSV, manifest), encoding through the
configured encoder, plugin settings, Take Recorder workflow, and determinism tests. Plan:
`phase-5-plan.md`.

- Recording starts from a console command (`IR.Record`) or Blueprint, in Play-in-Editor or
  `-game`, in editor builds.
- The determinism test runs in the engine-backed gate: a scripted scene recorded twice in
  fixed-step time gives byte-identical radiometric files and identical metadata rows.
- Each manifest records the recording's wall-clock duration and throughput, from which
  NFR-3's recording figure is read.

### Phase 6: Material-authored and zero-touch providers

Material-authored provider with per-pixel override, and the zero-touch GBuffer fallback,
on stage 1.

### Phase 7: Radiometry, range, and time of day

Stefan-Boltzmann radiance and emissivity, radiance-space detector integration, atmospheric
attenuation and range-driven fidelity falloff, solar loading, diurnal thermal lag, cloud
cover, and the time-of-day control.

### Phase 8: Sensor realism

Fixed-pattern noise, optical blur, detector response (time constant), dead and hot pixels,
vignetting, automatic gain control, and additional palettes.

### Phase 9: UAV, scene integration, and performance

UAV pawn, forest survey scene, mission-style sensor control, the urban and flood scenario
profiles tuned against the physical model, and a performance pass on dense scenes.

## 6. Out of scope

- Full per-band Planck integration and radiometric calibration to a specific real sensor.
  A broadband approximation is used instead.
- Multispectral or SWIR / MWIR behaviour. The target band is LWIR.
- Real atmospheric models (MODTRAN-style). A single-coefficient attenuation is used.
- Fully stateful transient heat simulation (event-driven thermal history such as a
  recently shaded surface, an engine cooling after shutoff, or heat spreading from a newly
  ignited fire). The analytic diurnal model approximates the typical daily cycle instead.
- Path tracing.
- Recording in packaged shipping builds. Recording is an editor-hosted workflow.
- Real-time video encoding and network streaming, and Movie Render Queue integration
  (see `backlog.md`).

## 7. Traceability

| Requirement | Phase | Verification |
| --- | --- | --- |
| FR-1, FR-2, FR-3 | 1, 3 | Unit test (FOV), functional test |
| FR-4 | 3 | Functional test (two sensors) |
| FR-5 | 3, 7 | Unit test (integration weights), functional test (mean invariance) |
| FR-6, FR-31 | 3 | Unit test (frame index), functional test |
| FR-7 | 2 | Unit test (class lookup), manual |
| FR-8 | 2, 9 | Load-and-assert (DataTable against CSV) |
| FR-9, FR-10 | 6 | Functional test |
| FR-11 | 2, 3 | Load-and-assert, unit test |
| FR-12 to FR-17 | 7 | Unit tests (math), functional test |
| FR-18 | 1, 3 | Unit test (hash determinism and statistics) |
| FR-19 to FR-24 | 8 | Unit tests, functional test |
| FR-25 | 1, 3 | Manual |
| FR-26 to FR-29 | 3 | Unit test (clamping), manual |
| FR-30, FR-32 to FR-37 | 5 | Functional test (determinism), manual |
| FR-38, FR-39 | 3 | Load-and-assert (DataTable against CSV) |
| FR-40 | 3, 4, 5 | Review, manual |
| FR-41 | 3 | Manual (CSV produced) |
| NFR-1, NFR-2 | All | Review, functional test |
| NFR-3 | 3, 5, 9 | Benchmark mode |
| NFR-4, NFR-5, NFR-8, NFR-10 | All | Review, CI checks |
| NFR-6, NFR-7 | 3, 5 | Unit and functional tests |
| NFR-9 | 4 | The gate itself |

## 8. Revision log

- **2026-10-11** Initial requirements.
- **2026-10-18** Phase 2 scoped to the forest profile only (FR-5a at the time).
- **2026-10-20** Restructured. Added multiple sensors, detector integration, the sensor
  frame rate and simulation clock, runtime control, recording and replay, presets,
  configuration, benchmarking, determinism, the verification gate, and reference sensors
  and hardware. NETD is now specified in Kelvin. Requirements were renumbered; the mapping
  from the previous IDs is below. The roadmap was revised: Phase 2 closed after the stencil
  provider, and the pipeline refactor, verification gate, and recording precede the
  remaining providers and the physics.

| Previous ID | Current ID |
| --- | --- |
| FR-1 | FR-2 |
| FR-2 | FR-3 |
| FR-3 | FR-1 |
| FR-4 | FR-7 |
| FR-5 | FR-9 |
| FR-5a | FR-8 |
| FR-6 | FR-10 |
| FR-7 | FR-11 |
| FR-8 | FR-12 |
| FR-9 | FR-13 |
| FR-9a to FR-9d | FR-14 to FR-17 |
| FR-10 | FR-18 |
| FR-11 | FR-19 |
| FR-12 | FR-20 |
| FR-13 | FR-22 |
| FR-14 | FR-23 |
| FR-15 | FR-24 |
| FR-16 | FR-25 |
| FR-17 | FR-26 to FR-28 (single collection superseded) |
| NFR-1 to NFR-5 | Unchanged IDs; NFR-3 rewritten |
