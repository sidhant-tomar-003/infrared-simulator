# Design

This document describes the architecture and the thermal and sensor model. It is the
technical companion to `requirements.md`; requirement IDs (FR-n, NFR-n) refer to that
document. Each section states its status: **Built** (implemented and verified in the named
phase) or **Planned** (scheduled for the named phase in `requirements.md` section 5).

## 1. Architecture

### 1.1 Pipeline

```
Driver            live pawn and input | Level Sequence (authored, or recorded with Take Recorder)
                       |
Simulation clock  realtime | fixed-step  ->  simulation time, per-sensor frame index   (section 5)
                       |
World             AIRThermalEnvironment: ambient, scenario profile, time of day, sun,
                  cloud, thermal mode -> MPC_IRWorld + shared class lookup texture     (section 7)
                       |
Stage 1 (signal)  per sensor: SceneCapture2D (trimmed, fixed exposure) rendering at
                  detector resolution x k; M_IRSignal replaces the tonemapper
                  -> RT_Signal: delta-T, class ID, range                             (section 3)
                       |
Stage 2 (sensor)  per sensor, at detector resolution: detector integration, optics,
                  response, noise, gain control, palette (DrawMaterialToRenderTarget)
                  -> RT_Radiometric (Kelvin, 32-bit float) and RT_Display (8-bit)     (section 4)
                       |
Sinks             display widget | disk (PNG, EXR, CSV, manifest) | future adapters   (section 6)
```

Each sensor owns its stage 1 and stage 2 resources; the world layer is shared by all
sensors (FR-4). Stage 1 depends on the scene. Stage 2 depends only on the stage 1 output,
the sensor parameters, and the clock, so sensor effects are testable without a scene.

Status: Built (Phase 3): stages 1 and 2 and the clock in checkpoint 3; the sensor
component, world environment, and display sink in checkpoint 4. Recording drivers and the
disk sink follow in Phase 5. Phases 1 and 2 ran one post-process material (`M_IRPostProcess`, math in
`IRPostProcess.ush`, both retired in checkpoint 3) that computed the signal, noise,
grading, and palette in a single pass, with all runtime parameters in `MPC_IRSensor`. The
single pass cannot supersample (noise would land on the render grid,
not the detector grid), cannot host detector-resolution passes such as blur and gain
control reductions, and cannot export radiometric data because its output already has the
palette applied. The two-stage split removes these limits.

### 1.2 Operating modes

- **Live.** Realtime clock, typically the Preview fidelity preset, display sink. Quick
  captures to disk are possible on the realtime clock (FR-37).
- **Record.** Fixed-step clock at the output frame interval, a Level Sequence as the
  driver, a chosen fidelity preset, beauty-view world rendering optionally disabled, disk
  sink (FR-34).

### 1.3 Components

| Component | Kind | Responsibility | Status |
| --- | --- | --- | --- |
| `UIRSensorComponent` | Scene component | Creates and owns its scene capture, the stage 1 and stage 2 material instances and targets, and the sensor parameters; calls its frame sinks after each frame. Attaches to any rig and looks along +X. | Built (Phase 3, checkpoint 4); validated setters in checkpoint 5 |
| `AInfraredSensor` | Actor | Placement wrapper: root `UIRSensorComponent` and an editor-only arrow along the view direction. | Built (Phase 1; a wrapper since Phase 3 checkpoint 4) |
| `AIRThermalEnvironment` | Actor, one per world | World parameters, writes `MPC_IRWorld`, builds the shared class lookup texture. Placeable and animatable in Sequencer. | Built (Phase 3, checkpoint 4); Sequencer keys in checkpoint 5 |
| `UIRSimClockSubsystem` | World subsystem | Simulation time and per-sensor frame index. | Built (Phase 3, checkpoint 3; realtime mode) |
| `UIRSensorInputComponent` | Actor component | Default live controls: Enhanced Input actions to the active sensor's API (section 7.3). | Built (Phase 3, checkpoint 5B) |
| `UIRFixedStepTimeStep` | Engine custom time step | Fixed-step time for render mode. | Built (Phase 5, checkpoint 1) |
| `UIRBenchmarkSubsystem` | World subsystem | Benchmark sweep and timing CSVs (`IR.Benchmark`). | Built (Phase 3, checkpoint 2) |
| `IIRFrameSink`, `UIRDisplayWidget`, `UIRDiskSink` | Interface and implementations | Consume sensor frames (`FIRSensorFrame`, `IRSensorTypes.h`). The display widget is the base class of `WBP_IRDisplay`. | Built (interface and display widget, Phase 3 checkpoint 4; disk sink, Phase 5 checkpoint 2) |
| `UIRRecordingSubsystem` | World subsystem | Owns and ticks the running recording session. Render mode (`IR.Record`, `StartRecording`): fixed-step time, fidelity, beauty view, warm-up, sequence playback, restore. Live capture (`IR.Capture`). | Built (live capture, Phase 5 checkpoint 2; render mode, checkpoint 3); encoding checkpoint 4 |
| `FIRRecordingFormat` (`IRRecordingFormat.h`) | Pure helper | Recording file names, `frames.csv`, the 8-bit display value, `manifest.json`. | Built (Phase 5, checkpoint 2) |
| `FIREncoding` (`IREncoding.h`) | Helper | Encoder presets, argument expansion, frame lists from `frames.csv`, finding the encoder, the manifest's encoding fields; runs the encoder in the background (`IR.Encode`). | Built (Phase 5, checkpoint 5) |
| `FIRScenarioClassRow`, `FIRScenarioProfile` | Struct, pure helper | Scenario rows and class lookup packing. | Built (Phase 2) |
| `FIRSensorPresetRow`, `EIRPalette`, `EIRFidelity` (`IRSensorTypes.h`) | Struct, enums | Sensor preset rows; palette; fidelity presets. | Built (Phase 3, checkpoint 5A) |
| `UIRSensorSettings`, `UIRSensorLocalSettings` | Developer settings | Shared and machine-local plugin settings. | Built (shared, Phase 3 checkpoint 5A; recording, Phase 5 checkpoint 2; encoding and local settings, Phase 5 checkpoint 5) |
| `FInfraredSensorMath` | Struct | FOV, grade, and palette math, unit-tested. | Built (Phase 1) |
| `FIRNoise`, `FIRTiming`, `FIRSampling`, `FIRGeometry`, `FIRDisplay`, `FIRParamRange` (`IRMath.h`) | Structs | Noise hash and Gaussian, frame index, detector integration blocks and render-pixel cap, slant range, interim display mapping, parameter clamping. Mirrored by `IRCommon.ush`, `IRSignal.ush`, and `IRSensor.ush`, unit-tested. | Built (Phase 3, checkpoints 1 and 3) |

New types use the `IR` prefix. `AInfraredSensor` and `FInfraredSensorMath` keep their names
so placed actors and existing references stay valid.

## 2. Rendering constraints and capture configuration

### 2.1 Post-process access constraint

In the deferred renderer a post-process material samples only the GBuffer and scene
textures: base colour, normal, metallic, roughness, specular, scene depth, custom depth and
stencil, and the scene colour. There is no temperature channel, so temperature must be
transported through something a post-process can read. That transport is the temperature
provider (section 3).

### 2.2 Capture configuration

Status: Built (Phase 3, checkpoints 2 to 4). The sensor component creates its scene capture
at BeginPlay and configures it in C++ (`IRSensorComponent.cpp`). `bTrimCapture` (default
on) switches back to the engine's default capture for cost comparison; the flag list is
`TrimmedShowFlagNames`, and a name missing from the running engine version is logged and
skipped. The render-pixel cap arrives in checkpoint 5.

- **Trimmed show flags.** The signal needs scene depth, the base pass (GBuffer for normals
  and the zero-touch provider), custom depth and stencil, and emissive (material-authored
  provider). The capture disables, through its `ShowFlagSettings`, everything else that
  costs GPU time: lighting (which removes direct lighting, shadows including virtual
  shadow maps, and Lumen global illumination and reflections), ambient occlusion,
  screen-space reflections, fog and volumetrics, bloom, motion blur, depth of field, eye
  adaptation, lens effects, and vignetting. Solar loading (section 3.5) is computed
  analytically from GBuffer normals and does not need engine lighting. The project enables
  Lumen, virtual shadow maps, and ray tracing in `Config/DefaultEngine.ini`; an untrimmed
  capture pays for all of them. The exact flag list is maintained in the C++ and in
  `asset-reference.md`, and is confirmed by the benchmark (section 10).
- **No anti-aliasing.** The capture turns anti-aliasing off in both configurations. With it
  on, the capture filters the stage 1 output after `M_IRSignal` has written it: at a class
  edge the pixels either side read class 0.1 and 1.9 instead of 0 and 2, with offsets and
  ranges blended the same way, and ranges on a flat panel were off by up to 0.13 m at the
  image border. The blend was the same in two renders of the same frame, so it is a
  post-process filter (FXAA, which runs after tonemapping) rather than temporal jitter.
  Built (Phase 4, checkpoint 3); the functional tests `MeanUnderK`, `Noise`, and
  `SlantRange` fail with it removed.
- **Fixed exposure, no bloom.** The capture's post-process settings fix exposure (manual,
  bias 0) and disable bloom, so the linear scene colour read by stage 1 carries authored
  values unscaled and without halos.
- **Blendable location.** `M_IRSignal` uses "Replacing the Tonemapper"
  (`BL_ReplacingTonemapper`). It receives the linear HDR scene colour, and its output is not
  re-curved by an engine tonemapper. The capture source is `SCS_FinalColorHDR` into a float
  target, so no LDR encoding is applied. Built (checkpoint 3). In UE 5.5 the tonemap pass
  runs for `SCS_FinalColorHDR` (in its HDR output mode), and a "Replacing the Tonemapper"
  material takes that pass's place (`PostProcessing.cpp`), so the material runs at this
  location with this source.
- **Render resolution.** Detector resolution times the supersample factor `k`. A settings
  cap on effective render pixels (default 12 MP) keeps video memory within the 8 GB of the
  reference hardware. When a preset combination exceeds the cap, `k` drops to the largest
  value within it (for example `k = 3` for the H30T at Reference fidelity) and the reduction
  is logged once. Built (checkpoint 5): `UIRSensorSettings::MaxRenderMegapixels` and
  `UIRSensorComponent::GetEffectiveSupersampleFactor`.
- **Scene-texture extents.** A capture larger than the beauty view enlarges the shared
  scene textures. UE 5.5 has no per-capture opt-out (`bExcludeFromSceneTextureExtents`
  exists only in later engine versions), so in 5.5 the render-pixel cap is the control; the
  opt-out is adopted when the minimum engine version rises (`backlog.md`).
- **Per-sensor targets.** Each sensor creates its render targets at runtime. The shared
  `RT_IRSensor` asset is retired, because resizing an asset during play modifies the asset
  in the editor and lets sensors overwrite each other. Built (checkpoint 4): signal,
  radiometric, and display targets are all created per sensor; the display target is
  bilinear-filtered for the display widget, the others nearest.
- **Cadence.** `bCaptureEveryFrame` is off. The sensor calls `CaptureScene()` only when its
  frame index advances (section 5.1). Built (checkpoint 3).
- **Persistent view state.** `bAlwaysPersistRenderingState` is on. The engine adds a
  post-process material to a view only when the view has a view state
  (`UMaterialInterface::OverrideBlendableSettings`), and a scene capture keeps one only with
  `bCaptureEveryFrame` or `bAlwaysPersistRenderingState`. With both off, the signal material
  is skipped without a warning and the capture writes plain scene colour (found at the
  checkpoint 3 build).

### 2.3 Custom depth cost

The custom depth pass draws every primitive with Render CustomDepth enabled a second time.
In dense scenes the dominant surface should be the profile's untagged class 0, with only the
minority surfaces tagged.

## 3. Stage 1: signal

### 3.1 Signal target

Status: Built (Phase 3, checkpoint 3); precision tested by the Phase 4 functional tests
`ClassMapping`, `SlantRange`, and `FarRange`. 32-bit float since Phase 5 checkpoint 4.

`RT_Signal` is an RGBA 32-bit float target at render resolution, written by `M_IRSignal`
(`IRSignal.ush`):

| Channel | Content | Unit |
| --- | --- | --- |
| R | Apparent temperature offset from ambient | K |
| G | Class ID (stencil value; 255 marks a material-authored surface) | integer |
| B | Range along the view ray, clamped to 60 000 m (also the sky value) | m |
| A | Unused | |

Alpha is not used because a post-process material's output alpha is not reliably written
through to the capture target. Emissivity, which an earlier draft put in A, is a property of
the class and is looked up from the class ID where it is needed (section 3.6). A stencil
value with no row in the profile reads as class 0. Range is the slant range,
`depth * sqrt(1 + (x * tan(hfov / 2))^2 + (y * tan(vfov / 2))^2)` for a pixel at `(x, y)`
in `[-1, 1]` (`FIRGeometry::SlantRangeMeters`); the actor passes the two tangents to the
material, so the shader does not depend on view uniforms. The depth is first corrected for the engine's decode
(`FIRGeometry::SceneDepthFromEngine`): UE 5.5 reconstructs scene depth with a 1e-8 epsilon in
the denominator (`CreateInvDeviceZToWorldZTransform`), which returns `D / (1 + 1e-8 * D)` for
a true depth `D` in centimetres, 2% short at 20 km and 6% at 60 km (measured by the
functional test `FarRange` before the correction).

The class lookup (section 3.2) stores offsets as 16-bit floats, which have 11 significant
bits. The spacing between representable values is 0.0078 K for offsets of 8 to 16 K, 0.016 K
for 16 to 32 K, 0.031 K for 32 to 64 K, and 0.25 K for 256 to 512 K (fires). An absolute
temperature near 288 K would quantize to 0.25 K, coarser than a 50 mK NETD, so stage 1
carries the offset from ambient. Noise and absolute temperature are computed in stage 2 at
32-bit precision. The functional test `ClassMapping` (section 14) renders a ramp of class
offsets across these bands and checks that the signal holds each as the 16-bit float of the
offset, within half the spacing above.

Range is computed in the shader and written at 32-bit precision. The stage 1 material is the
last post-process pass (anti-aliasing is off, section 2.2), so it writes into the capture's
target directly (`AcceptOverrideIfLastPass` in `PostProcessing.cpp`) rather than into a
16-bit intermediate. Range precision is relative (NFR-2): `SlantRange` and `FarRange` (10 m
to 50 km) require an error of at most 1e-5 of the range, or 2 mm where that is larger, and
log the largest relative error. Measured on the reference GPU (2026-11-12): at most 2.6e-6
of the range from 600 m to 50 km (5 cm at 20 km), from the 32-bit arithmetic of the depth
buffer, the engine's depth decode, and the slant-range formula; and at 10 to 600 m a depth
about 0.8 mm short whatever the distance (up to 1.2 mm of range at the corners of a 90°
view). The constant offset's cause is not identified (`backlog.md`); the test geometry
places the panel's face at the nominal distance exactly in 32-bit arithmetic. Until Phase 5 checkpoint 4 the target was 16-bit float, which spaced ranges 0.5 m
apart at 1 km, 8 m at 10 km, 16 m at 20 to 32 km, and 32 m beyond, and on the reference GPU
(RTX 4060 Laptop, D3D12) rounded the shader's values toward zero, reading up to one spacing
low.

Temperatures are authored in degrees Celsius (ambient) and kelvin (differences, equal in
magnitude). Radiometric math uses kelvin. Radiometric output reports kelvin.

In Phase 7, R becomes the at-aperture radiance relative to the ambient radiance (after
emissivity and atmosphere, section 3.6), scaled to stay within the same precision.

### 3.2 Stencil-class provider (default)

Status: Built (Phase 2); in stage 1 since Phase 3.

- Surfaces are tagged with a Custom Stencil integer class (Render CustomDepth Pass on, plus
  CustomDepth Stencil Value). Tagging is per primitive component, so one mesh has one
  class; per-material detail within a mesh uses the material-authored provider (section
  3.3).
- A lookup table maps each class to `(delta_T_from_ambient, emissivity)`, and stage 1
  computes `T_apparent = T_ambient + delta_T_class`.
- Translucent surfaces (for example water) carry a class only when their material allows
  custom depth writes.

#### Scenario profiles

The class lookup table is grouped into scenario profiles, each a dictionary that defines
what the stencil classes mean for a mission type. Swapping the profile retargets the
sensor to a different environment without re-authoring materials.

Two IDs are stable across every profile, so detection targets stay consistent:

- **Class 4 = warm body** (wildlife, survivor, person in water).
- **Class 5 = hotspot / fire** (flame, smoulder, engine, flare).

Class 0 is the profile's **default background**, used for any untagged surface, so an
untagged scene reads as plausible terrain. Classes 1 to 3 and 6 are scenario-specific. The
forest profile is shipped. The urban and flood profiles are specified here and authored in
Phase 9 (FR-8).

**Forest / wildland (shipped).** Untagged reads as dry, grassy terrain. Committed values
are in `Plugins/InfraredSensor/Data/Scenarios/ScenarioForest.csv`.

| Stencil | Class | delta_T vs ambient (K) | Emissivity |
| --- | --- | --- | --- |
| 0 | dry / grassy terrain (background) | +6 | 0.92 |
| 1 | foliage / canopy | 0 | 0.96 |
| 2 | bare soil / rock | +4 | 0.90 |
| 3 | water | -3 | 0.96 |
| 4 | warm body | +12 | 0.98 |
| 5 | hotspot / fire | +80 | 0.90 |
| 6 | man-made / metal | +2 | 0.20 |

**Urban / earthquake relief (Phase 9).** Untagged reads as concrete or rubble.

| Stencil | Class | Typical delta_T vs ambient | Emissivity |
| --- | --- | --- | --- |
| 0 | concrete / rubble (background) | small positive (solar loaded) | 0.92 |
| 1 | asphalt / road | moderate positive (solar loaded) | 0.93 |
| 2 | void / cavity / shadowed gap | small negative | 0.90 |
| 3 | water / leak | small negative | 0.96 |
| 4 | warm body (survivor) | moderate positive | 0.98 |
| 5 | hotspot / fire / smoulder | large positive | 0.90 |
| 6 | vehicle / structural metal | variable | 0.10 to 0.30 |

**Flood / sea rescue (Phase 9).** Untagged reads as open water.

| Stencil | Class | Typical delta_T vs ambient | Emissivity |
| --- | --- | --- | --- |
| 0 | open water (background) | small negative | 0.96 |
| 1 | shore / land | small positive | 0.92 |
| 2 | debris / flotsam | about 0 | 0.94 |
| 3 | wet / submerged structure | small negative | 0.95 |
| 4 | warm body (person in water) | moderate positive | 0.98 |
| 5 | hotspot / engine / flare | large positive | 0.90 |
| 6 | boat / hull / metal | variable | 0.10 to 0.30 |

#### Class lookup transport

- The profile is a DataTable of `FIRScenarioClassRow` (`Stencil : int32`,
  `ClassName : FName`, `DeltaTFromAmbient : float`, `Emissivity : float`).
  `FIRScenarioProfile::BuildClassLUT` packs it into a dense array indexed by stencil value:
  gaps take the stencil-0 background row, negative stencils are skipped.
- The array is uploaded as a runtime `N x 1` RGBA 16-bit float texture (`R` delta-T,
  `G` emissivity; `B` and `A` are reserved for solar absorptivity and thermal inertia,
  section 3.5) and sampled at `(stencil + 0.5) / N`. A Material Parameter Collection holds
  scalars and vectors but not textures, so the texture is bound on each sensor's dynamic
  material instance.
- Stencil 255 is the material-authored marker and bypasses the lookup. Any other stencil
  at or beyond `N` reads the background class (since Phase 3; Phase 2 clamped to the last
  row through the sampler).
- The scenario is a property of the world, not of a sensor. Since Phase 3 checkpoint 4 the
  profile and the texture belong to `AIRThermalEnvironment`, which builds the texture once
  and rebuilds it only when the profile changes; every sensor binds the same texture on its
  stage 1 instance. Without an environment, sensors set `NumClasses` to 0 and stage 1 uses
  its luminance fallback.
- The solar and thermal-inertia fields are added to the row struct with section 3.5, which
  re-imports the CSV and extends the load-and-assert test.

### 3.3 Material-authored provider (override)

Status: Planned (Phase 6).

- A material opts in by routing its output through `MF_IRAuthoredThermal`. The authored
  material uses the Unlit shading model. While the world `ThermalMode` flag is on, its
  emissive output is the authored temperature offset from ambient in kelvin. Because stage 1
  reads linear scene colour at fixed exposure with no bloom (section 2.2), that value
  arrives unchanged.
- The owning primitive is tagged with stencil 255. Stage 1 reads the scene colour as the
  temperature offset at those pixels and the class lookup everywhere else. The marker is
  per component and the value is per material, so a tree tagged 255 shows different bark
  and leaf temperatures from its two materials.
- Provider mode 1 (whole-frame material) reads every pixel as authored, for fully authored
  scenes.
- `ThermalMode` is a world flag, so authored materials also show their thermal emissive in
  the beauty view. Toggling the flag around each capture and a shading-model switch for dual
  appearance are deferred (`backlog.md`).

### 3.4 Zero-touch fallback

Status: Planned (Phase 6).

For untagged, non-authored surfaces in provider mode 2, stage 1 derives a coarse apparent
temperature from the GBuffer: the ambient baseline plus small modifiers from base-colour
luminance and roughness. It guarantees output on an untouched scene at the lowest
fidelity.

### 3.5 Ambient, solar loading, and time of day

Status: Planned (Phase 7).

A thermal sensor sees emitted heat, not reflected light, so the sun appears as heating,
not as glare. Three stateless terms sit on top of the provider's base apparent
temperature, all driven by simulation time (section 5):

1. **Ambient as master dial.** `T_ambient` is a function of time of day.
2. **Instantaneous solar loading.**
   `dT_solar = f_cloud * S * k_solar_class * max(0, dot(N, L_sun))`, with `N` the GBuffer
   world normal, `L_sun` the sun direction, `S` the solar intensity for the time of day,
   and `k_solar_class` the per-class solar absorptivity. It produces sun-versus-shade
   differential and sun-baked false hotspots; thermal crossover follows as `S` approaches
   0. Without a shadow sample, a sun-facing surface heats even when occluded; sampling the
   engine's lit result as a sun-exposure mask is a later refinement.
3. **Diurnal thermal lag.** Under a periodic daily forcing, a surface settles into a
   phase-lagged, amplitude-damped copy of it, so inertia is modeled per class by an
   amplitude and a lag derived from one thermal-inertia value:
   `T_apparent(t) = T_ambient(t) + dT_class + dT_solar + f_cloud * A_class * daily(t - phi_class)`.
4. **Cloud cover.** `f_cloud = 1 - CloudCover` scales both solar terms, read as average
   cloudiness so far in the day. It can be split later into current and accumulated
   cloudiness, and can also damp night-time radiative sky cooling once that term exists.

Event-driven thermal history (a surface shaded an hour ago, an engine cooling after
shutoff) needs a stateful transient simulation and is out of scope.

Open questions, to settle at the start of Phase 7:

- **Clock to time of day.** How simulation time drives `TimeOfDay` (FR-16, FR-31). The
  likely form is a start time and a rate on `AIRThermalEnvironment`,
  `TimeOfDay = (StartTimeOfDay + SimTime * TimeOfDayRate / 3600) mod 24`, with rate 1 for real
  time, larger rates for compressed days, and 0 to hold a fixed hour. A fixed hour keyed
  directly in Sequencer is the alternative for replays.
- **Ambient and time of day.** Whether `AmbientTemp` stays an authored value or becomes a
  function of `TimeOfDay` (the "master dial" of term 1), for example a daily curve set by
  a minimum, a maximum, and the hour of the peak. If derived, an override keeps a directly
  authored ambient available for tests and fixed-condition scenarios.

### 3.6 Radiometry and range

Status: Planned (Phase 7).

**Temperature to radiance.** Broadband Stefan-Boltzmann approximation,
`L_obj = emissivity * sigma * T_apparent^4`, with `sigma` folded into a tunable gain. A
linearized form `L_obj ~= L_ambient + k * (T_apparent - T_ambient)` is available.

**Range.** With scene depth `d`, atmospheric extinction `beta`, and characteristic sensor
range `R_ref`, normalized range is `r = d / R_ref`:

- atmospheric blend: `tau = exp(-beta * d)`,
  `L_sensor = tau * L_obj + (1 - tau) * L_path`, so distant objects wash toward the path
  radiance;
- contrast falloff, noise growth, and blur growth increase with `r`.

A sensor that is unusable past about ten metres and one usable to kilometres are the same
shader with different `beta` and `R_ref`.

**Where it runs.** Emissivity and the atmospheric blend apply per render sample in stage 1,
because they need per-sample emissivity and depth. Stage 2 integrates radiance over each
detector footprint (section 4.1) and reports apparent temperature as brightness
temperature (emissivity 1), the convention of radiometric cameras.

## 4. Stage 2: sensor

Status: Built (Phase 3, checkpoint 3) for integration, temporal noise, mapping, and
palette; Phase 8 for the rest. Stage 2 runs once per sensor frame at detector resolution, as materials
drawn into the sensor's targets with `DrawMaterialToRenderTarget`. The math lives in
`IRSensor.ush`. One material, `M_IRSensorStage`, serves both outputs through an `OutputMode`
parameter; each sensor holds two dynamic instances of it (radiometric and display), so the
two draws of one frame never depend on a parameter change between them.

### 4.1 Detector integration

Each detector averages its `k x k` block of render samples (a box filter matching the
detector footprint).

- Until Phase 7 the average is taken over the temperature offset, a linear stand-in.
- From Phase 7 the average is taken over radiance. A pixel's radiance is then the
  area-weighted mix of the radiances of its parts, the mixing model used to retrieve
  sub-pixel fire temperatures from satellite thermal imagery (Dozier 1981). Because
  radiance grows with `T^4`, a hot fraction occupying a small part of a detector raises its
  reading far more than its area share, which is the effect that makes small fires
  detectable.
- The class ID takes the centre sample (a label, not a quantity). The range takes the
  centre sample.

### 4.2 Optics

A separable Gaussian (MTF) with radius in texel units (`1 / detector size`), optionally
angular through the FOV, growing with normalized range `r`.

### 4.3 Noise

- **Temporal.** Gaussian with standard deviation equal to NETD in kelvin, added to the
  apparent temperature before display mapping. Uniform values come from the PCG integer
  hash of (detector x, detector y, frame index, sensor seed); a Box-Muller transform makes
  them Gaussian. PCG is the default recommended by the GPU hash study of Jarzynski and
  Olano (2020). Integer hashing removes the precision loss of the as-built float hash,
  whose first step `frac(P * 345.45)` keeps about 32 distinct values at detector x = 1280
  and about 8 after one hour of accumulated time. The same frame index and seed always
  reproduce the same noise. The shader receives the frame index and seed as floats, exact
  below 2^24, so both are reduced modulo 2^24 on the CPU and the GPU alike; the noise
  pattern therefore repeats after 2^24 frames (about 6.5 days at 30 Hz). The hash and the
  Gaussian are implemented in `IRMath.h` (`FIRNoise`) and mirrored exactly by
  `IRCommon.ush`. NETD default: 0.05 K. Built (checkpoint 3), replacing the Phase 2
  uniform amplitude in display units. At the interim `ThermalSpan` of 60 K, 0.05 K is
  0.08 % of the display range, below one 8-bit step, so the default image shows no visible
  grain where Phase 2 did. Visible grain needs a narrower span or a larger NETD, as on a
  real camera at high gain.
- **Fixed pattern.** A per-detector offset and gain from the hash of (x, y, sensor seed),
  independent of frame index. Drift is a function of simulation time (Phase 8).

### 4.4 Detector response

A microbolometer integrates scene radiance with a thermal time constant of 8 to 12 ms.
Within one 30 Hz frame (33 ms) that produces smear along fast motion. Render mode models it
with `k_t` temporal sub-samples per sensor frame, weighted by `exp(-dt_i / tau)`, where
`dt_i` is the age of each sub-sample. Live mode uses `k_t = 1`. The weights depend only on
simulation time, so the result is independent of the render rate (Phase 8).

### 4.5 Artefacts

Dead and hot pixels from the seeded hash, and vignetting, each toggleable (Phase 8).

### 4.6 Gain control and display mapping

- **Interim mapping (Built, Phase 2; in stage 2 since Phase 3 checkpoint 3).**
  `V = 0.5 + delta_T / ThermalSpan`: ambient reads mid-grey and plus or minus
  `ThermalSpan / 2` fills the range, then `V = saturate((V - Level) * Gain)`
  (`FIRDisplay::DisplayValue`). The luminance fallback of stage 1 is encoded as
  `delta_T = (luminance - 0.5) * ThermalSpan`, so it maps back to the Phase 2 grey. It is
  replaced by automatic gain control in Phase 8.
- **Automatic gain control (Phase 8).** A percentile window of the frame's signal, found by
  a downsampled reduction, maps to 0..1, with manual gain and level override. Temporal
  smoothing uses `alpha = 1 - exp(-dt / tau_agc)`.

### 4.7 Palette

White-hot (identity) and black-hot (inverted) are built. A false-colour ramp (ironbow)
through a 1D gradient texture arrives in Phase 8. Selection is a per-sensor parameter.

### 4.8 Order of operations

Detector integration, optics, detector response, noise (temporal and fixed pattern),
radiometric output (apparent temperature in kelvin, 32-bit float), gain control and
mapping, palette, display output (a 16-bit float target in the session, the same as
Phase 2; 8-bit PNG on disk, section 6.4). The display target's alpha is not defined after
`DrawMaterialToRenderTarget` with an opaque material, so a widget shows it through a
user-interface material that ignores alpha (`M_IRDisplayUI`, `asset-reference.md`).

## 5. Time and determinism

### 5.1 Simulation clock

Status: Built (Phase 3, checkpoint 3), realtime mode.

`UIRSimClockSubsystem` provides the simulation time in double precision. In realtime mode it
is the world's time (`UWorld::GetTimeSeconds`), which advances by the world's delta time,
stops while the game is paused, and follows time dilation. Each sensor's frame index is
`floor(SimTime * FrameRateHz + 0.001)` (`FIRTiming::FrameIndex`). The 0.001-frame tolerance
absorbs floating-point error in accumulated time, which would otherwise repeat one index and
skip the next at a frame boundary. A sensor captures and runs stage 2 only when its frame index
advances, and holds its last frame otherwise. The image therefore updates at the sensor's
rate, as a real camera's does, whatever the render rate, and at render rates above the
sensor rate the capture cost drops proportionally. In realtime mode, when the render rate
falls below the sensor rate, frame indices are skipped; live output is not frame-accurate.

### 5.2 Time modes

- **Realtime.** Engine time.
- **Fixed-step (Phase 5).** `UIRFixedStepTimeStep`, an engine custom time step installed for
  the duration of render mode, sets each tick's delta to one output frame interval and does
  not wait for the wall clock. While it is installed, simulation time is its step index times
  the interval (`FIRTiming::StepTime`), counted rather than summed from single-precision
  world deltas, so the frame index of a sensor at the output rate equals the step index
  exactly; it starts at 0 on the first frame after installation, so a recording's frame
  indices, and so its noise, do not depend on when in the session it started. It removes
  itself when a Play-in-Editor session ends. `IR.FixedStep <RateHz>` installs it by hand
  (`IR.FixedStep 0` restores realtime). Built (checkpoint 1). The recorder installs it for
  a recording and, after its warm-up frames, makes the current step step 0
  (`RestartAtZero`), so a recording's frame 0 is the first written frame whatever ran
  before it (checkpoint 3). The recorder also counts the steps itself (manual stepping,
  `SetManualStepping` and `AdvanceStep`): engine frames still get the fixed delta, but a
  step is a tick of the recording world's actors, so a frame in which that world does not
  tick (paused, for example) consumes no step. Installed by hand, the time step counts
  every engine frame, ticked or not. Movie Render Queue drives time the same way, through its own
  custom time step that replays precomputed frame timings. The output interval is one over
  the highest active sensor rate; a slower sensor holds frames and writes only when its
  frame index advances.

### 5.3 Determinism rules

- Time-dependent model code reads only `UIRSimClockSubsystem` (simulation time, frame
  index), never the wall clock (NFR-6).
- Random values come from the PCG hash of explicit inputs (position, frame index, seed),
  never from engine random streams.
- The capture has no anti-aliasing, so no filter blends the signal and no temporal method
  jitters the projection (section 2.2). The functional test `InfraredSensor.Functional.Noise`
  renders the same frame twice, with edges in view, and requires identical output.
- Stateful effects (detector response, gain-control smoothing, fixed-pattern drift) use
  time-step-aware formulas and reset at the start of a recording.
- A fixed-step render of the same sequence, presets, and seed reproduces the same
  radiometric frames on the same machine and build (NFR-7). The functional test
  `InfraredSensor.Functional.Determinism` records a scripted scene twice through the
  recorder and requires byte-identical PNG and EXR files and identical `frames.csv` rows
  (section 14). In Play-in-Editor, two 60-frame recordings of the same static view in a
  landscape level were byte-identical in every PNG, EXR, and `frames.csv` (2026-11-12); with
  the earlier 16-bit signal target a few range values flipped by one 16-bit step between
  runs (`phase-5-plan.md`, checkpoints 3 and 4). Across GPUs and drivers, output is to be
  compared within a tolerance, not yet measured (`backlog.md`).
- Anything that moves by the world's own time rather than the sequence (a looping
  material, a particle system, a Blueprint timeline started at begin play) is reproduced
  only if the recording starts at the same world time; render-mode recordings should be
  driven by the sequence.

## 6. Recording and replay

Status: Built (Phase 5): disk sink and live capture (checkpoint 2), render mode
(checkpoint 3), encoding (checkpoint 5); accepted 2026-11-12 (`phase-5-plan.md` section 7).

### 6.1 Drivers

Level Sequences are the replay format. A sequence is authored in Sequencer or recorded from
a live session with Take Recorder, which records actors and their properties into a Level
Sequence that plays back like any other sequence. Sensor and world parameters are
interpolatable properties (`Interp`) with validated setters (section 7.2), so a sequence
reproduces zoom, palette, ambient, and other changes.

### 6.2 Render mode

Status: Built (Phase 5, checkpoint 3), in `UIRRecordingSubsystem`.

A recording is started from the console or from Blueprint (`StartRecording` with
`FIRRecordOptions`) in Play-in-Editor or `-game` (editor builds; packaged recording is in
`backlog.md`):

```
IR.Record [<Sequence>] [Frames=N] [Rate=Hz] [Fidelity=Preview|Standard|Reference|Custom]
          [BeautyView=0|1] [Warmup=N] [Label=Name]
IR.Record Stop
```

`<Sequence>` is a level sequence's object or package path, or a reference copied from the
Content Browser. Without a sequence the recorder records `Frames` frames (default 300) of
whatever the world does. `Rate` defaults to the highest frame rate among the sensors,
`Fidelity` to `Custom` (each sensor keeps its supersample factor), `BeautyView` to 1, and
`Warmup` to the `WarmupFrames` setting. `OnRecordingFinished` reports the end to Blueprint.

1. Every sensor in the world that has begun play is recorded, including those the
   sequence spawns on its first frame (the recorder places the sequence there before it
   gathers the sensors, so a take recorded as spawnables is covered); sensors spawned later
   are not.
2. The recorder creates its own player for the sequence (`ULevelSequencePlayer`, never
   started, so it does not advance on its own); the recording covers the playback range,
   `floor(duration * rate)` frames. Without a sequence, the frame count is given. The
   sequence's bindings resolve in the play world as for any level sequence actor; the same
   sequence should not also play from an auto-play actor in the level.
3. It installs the fixed-step time step at the output rate, applies the fidelity preset to
   each sensor, and, with `BeautyView=0`, sets the game viewport's
   `bDisableWorldRendering`, leaving the GPU to the sensor captures.
4. Warm-up frames run in fixed-step time with the sequence on its first frame; nothing is
   written, so texture streaming and other caches settle.
5. On the next frame simulation time restarts at 0 (`RestartAtZero`), each sensor forgets
   its last frame index (`ResetFrameCadence`), and the disk sink starts in fixed-step mode
   (section 6.3). For each step n, before the world's actors tick
   (`FWorldDelegates::OnWorldPreActorTick`), the recorder moves the sequence to
   `start + n / rate`: a jump at step 0, then playback from the previous step, so event keys
   in between fire. Sequence evaluation is synchronous there, so the sensors, which tick in
   `TG_PostUpdateWork`, render the scene at that time. A sensor slower than the output rate
   writes only when its frame index advances.
6. On the step after the last frame, the sink writes every frame in flight and completes
   the manifest (`complete`), and the recorder removes the time step, restores the sensors'
   supersample factors and the beauty view, and stops its sequence player at the current
   time (actors keep their last evaluated state). `IR.Record Stop`, the end of play, or
   another time step replacing the recorder's ends the recording early, and the manifest
   says `stopped`.

The output rate is fixed for the recording; a sequence key that changes a sensor's frame
rate takes effect within it, but steps stay at the output rate. Steps count ticks of the
world's actors, so pausing the game (or anything else that stops the world ticking) delays
the recording without skipping frames. A recording and a live capture do not run together in one
world. The benchmark refuses to start while fixed-step time is installed, so during a
recording, and a recording refuses to start during the benchmark.

### 6.3 Sinks

`IIRFrameSink` receives each sensor frame: sensor identity, frame index, simulation time,
pose, a parameter snapshot, and the stage 2 targets.

- **Display sink.** Built (Phase 3, checkpoint 4): `UIRDisplayWidget`, the C++ base class of
  `WBP_IRDisplay`. It shows one sensor's display target in an Image named `SensorImage`
  through `M_IRDisplayUI`, upscaled with nearest or bilinear filtering (FR-25,
  `IRDisplay.ush`). The sensor is set with `SetSensor`, or else found at construction: the
  first sensor whose owning actor has the widget's `SensorTag`, or the first sensor in the
  world. Sinks are called on the game thread after a frame is queued for rendering; a sink
  that keeps data must copy it before the next frame. The frame carries the sensor, frame
  index, simulation time, pose, horizontal field of view, both stage 2 targets, and the
  parameter snapshot (`FIRSensorSnapshot`, from `UIRSensorComponent::MakeSnapshot`).
- **Disk sink.** Built (Phase 5, checkpoint 2): `UIRDiskSink`. For each frame it enqueues,
  on the render thread right after the frame's stage 2 draws, a copy of the display and
  radiometric targets into an `FRHIGPUTextureReadback` (through a render-graph copy pass, so
  the targets are in the right state). A render-thread poll copies a finished read-back into
  memory without waiting on the GPU, and accepts a slot only once that frame's copy command
  has run (a reused slot's read-back still reports the previous frame as ready); the game thread then writes the frames of each sensor
  in order: the PNG and EXR through the engine's image write queue, and a row of
  `frames.csv`. A bounded number of frames is in flight per sensor (`FramesInFlight`,
  default 4). In fixed-step mode a full queue holds the frame until the oldest is written,
  so no frame is dropped; in live captures a full queue (read-back slots or the image write
  queue) drops the frame and counts it in the manifest. When a session ends, every frame
  in flight is written and the image write queue is flushed before the manifest is
  completed.
- **Live capture (FR-37).** Built (Phase 5, checkpoint 2): `UIRRecordingSubsystem`, a world
  subsystem of play worlds. `IR.Capture Start [Label]` records every sensor in the world
  until `IR.Capture Stop` or the end of play (also `StartCapture` and `StopCapture` from
  Blueprint). On the realtime clock frames may drop; with fixed-step time installed
  (`IR.FixedStep`) the session is a fixed-step one and writes every frame.

### 6.4 Output layout and formats

```
<OutputRoot>/<YYYYMMDD-HHMMSS>_<SequenceName or capture label>/
  manifest.json
  <SensorName>/
    frames.csv
    display/<SensorName>_000000.png
    radiometric/<SensorName>_000000.exr
    <SensorName>.mp4                      (when encoding is enabled)
```

- **Names.** `<OutputRoot>` is the `OutputRoot` setting (default `Saved/IRRecordings`). A
  sensor's folder is its actor's name, with the component's name added when the actor has
  several sensors; names keep letters, digits, `_`, and `-`. Frame files carry the sensor's
  frame index, at least six digits.
- **Display.** 8-bit PNG (grey in RGB, opaque), palette applied, detector resolution: the
  display value in [0, 1] rounded to the nearest of 256 levels, without a transfer curve
  (`FIRRecordingFormat::DisplayToByte`).
- **Radiometric.** 32-bit float EXR, ZIP compression (the engine's EXR writer stores 32-bit
  float data as `FLOAT` channels and compresses with ZIP unless asked for no compression).
  Channels: R apparent temperature with noise (K), G class ID, B range (m); A is reserved
  and written as 1, so a later channel there leaves the layout unchanged. The noise-free
  temperature is not written (it needs a further stage 2 draw; `backlog.md`); it is
  recoverable from the noise, a function of detector position, frame index, and seed
  (`FIRNoise`, both recorded in `frames.csv`), or by rendering the same take with NETD 0.
  Uncompressed, a 1280×1024 frame is 21 MB; a setting disables radiometric output.
- **Metadata.** `frames.csv`, one row per written frame: `frame_index`, `sim_time_s`,
  `pos_x_cm`, `pos_y_cm`, `pos_z_cm`, `pitch_deg`, `yaw_deg`, `roll_deg`, `hfov_deg`,
  `detector_x`, `detector_y`, `supersample_k`, `frame_rate_hz`, `provider`, `profile`,
  `ambient_c`, `netd_k`, `gain`, `level`, `thermal_span_k`, `palette`, `seed`. The supersample
  factor is the rendered one (after the render-pixel cap); `ambient_c` is empty when the
  world has no environment, and `profile` reads `none`. Simulation time has nine decimals,
  positions four, other decimals six.
- **Manifest.** `manifest.json`, written when the session starts (`status` `recording`) and
  completed when it ends (`complete`, or `stopped` for a render-mode recording cut short):
  `manifest_version`, `mode` (`live` or `fixed-step`), `source` (the sequence's object path,
  or the label), plugin and engine versions, `output_rate_hz`,
  `radiometric`, `frames_in_flight`, start and finish times (UTC), and per sensor its name,
  actor, parameters at the start (preset, detector, `k`, rate, field of view, provider,
  profile, ambient, NETD, gain, level, span, palette, seed, trim), frames written and
  dropped, and first and last frame; then the totals, the wall-clock duration, and the
  throughput in frames per wall-clock second (NFR-3's recording figure). Encoding
  (section 6.5) adds, when it finishes, an `encoder` object (`executable`, `preset`) and per
  sensor an `encoding` object (`status`, `output`, `arguments`, `exit_code`, `seconds`,
  `message`).

### 6.5 Encoding

Status: Built (Phase 5, checkpoint 5), in `FIREncoding` (`IREncoding.h`).

When a render-mode recording ends with frames written, each sensor's display sequence is
encoded to video in the background, so play continues and the encoder may outlive the play
session. `FIRRecordOptions::bEncode` (console `Encode=0`) turns it off for one recording;
`IR.Encode [<SessionFolder>]` encodes a session again with the current settings (no
argument: the newest session under the output root; also live captures). Radiometric
frames are never encoded.

- **Encoder.** `UIRSensorLocalSettings::EncoderExecutable` (default `ffmpeg`): a full
  path, or a bare name looked up in the directories of `PATH` (with `.exe` added when the
  name has no extension). When none is found the recording keeps its image sequences, a
  warning names the setting, and the manifest records `no-encoder`.
- **Arguments.** `UIRSensorSettings::EncodePreset` picks a template: `H264` (default,
  libx264, CRF 18, 4:2:0, `.mp4`), `H265` (libx265, CRF 20, 4:2:0, `.mp4`), `FFV1`
  (lossless, grey, `.mkv`; MP4 cannot hold FFV1), `Custom` (`CustomEncodeArguments` and
  `CustomEncodeExtension`), or `Off`. Every preset starts
  `-nostdin -hide_banner -loglevel error -y -framerate {rate} -start_number {start} -i display/{sensor}_%06d.png -frames:v {frames}`;
  the 4:2:0 presets pad an odd detector dimension by one pixel, which 4:2:0 chroma requires.
  Tokens: `{rate}` (the sensor's frame rate from the first row of `frames.csv`, shortest
  decimal form, for example `8.7`), `{start}` (first frame index), `{frames}` (frame count),
  `{sensor}` (the sensor folder name and frame file prefix), and `{output}`
  (`<sensor>.<extension>`). The encoder runs in the sensor's folder, so every path in the
  arguments is relative and free of spaces (sensor names keep only letters, digits, `_`,
  and `-`); arguments are passed to the process directly, without a shell. The encoder
  starts with a console of its own, hidden, rather than detached without one
  (`FPlatformProcess::ExecProcess`): a launcher such as the Chocolatey `ffmpeg` shim starts
  the real encoder in turn, which inherits the hidden console instead of opening a visible
  window (seen in the first runs).
- **Frame list.** Read from `frames.csv`. Render-mode recordings write contiguous frame
  indices for every sensor (a sensor slower than the output rate advances by one per
  written frame). A live capture may skip indices; an image-sequence input stops at the
  first missing file, so a sensor with a gap is not encoded and the manifest records
  `skipped` with the frame after which the gap occurs.
- **Outcome.** A sensor is `encoded` when the encoder exits with 0 and the output file is
  not empty, otherwise `failed` with the end of the encoder's error output. Each outcome is
  logged and added to `manifest.json` (section 6.4).

### 6.6 Movie Render Queue (future option)

Movie Render Queue (MRQ) is not used. It renders the main camera rather than the sensor
captures, so a second exposure and tonemap configuration would have to match the live path.
Its custom post-process passes must be EXR. Its accumulation of spatial and temporal
samples per output frame would average the per-sample sensor noise and change the
simulated NETD. Movie Render Graph lists 32-bit post-process material rendering among its
unsupported features. Because stage 1 is a post-process material, it can later be added to
MRQ's additional post-process materials for side-by-side beauty and thermal renders; the
option is recorded in `backlog.md`.

## 7. Parameters and control

### 7.1 World and sensor parameters

World parameters live on `AIRThermalEnvironment` and are written to `MPC_IRWorld`; sensor
parameters live on each `UIRSensorComponent` and are written to that sensor's dynamic
material instances (FR-28). Defaults are the C++ initializers (NFR-8). Built (checkpoint 4):
`MPC_IRWorld` holds only the world scalars built so far (`AmbientTemp`); each phase adds its
own. The environment ticks before the sensors (`TG_PrePhysics` against
`TG_PostUpdateWork`), so a sensor frame always uses the current frame's world values. The
sensor ticks after movement and animation, so its capture uses the rig's final pose for the
frame.

#### World parameters

| Parameter | Unit / range | Default | Phase |
| --- | --- | --- | --- |
| `AmbientTemp` | °C, -50 to 60 | 15 | Built (2; on the environment since 3) |
| `ScenarioProfile` | DataTable (not an MPC value) | Forest (`DT_Scenario_Forest`) | Built (2; on the environment since 3) |
| `ThermalMode` | bool | off | 6 |
| `TimeOfDay` | h, 0 to 24 | 12 | 7 |
| `SunDirection` | unit vector | from level light | 7 |
| `SolarIntensity` | 0 to 1 (from time of day) | derived | 7 |
| `CloudCover` | 0 to 1 | 0 | 7 |
| `AtmosphericExtinction` (`beta`) | 1/m, 0 or more | 0 | 7 |
| `PathRadiance` | relative | derived from ambient | 7 |

#### Sensor parameters

All on `UIRSensorComponent`. Ranges are the setters' clamps (`IRSensorComponent.h`). The
defaults equal the default sensor preset (`BosonPlus640_50`) at Preview fidelity; the
`InfraredSensor.Presets.Csv` test checks them against the CSV.

| Parameter | Unit / range | Default | Phase |
| --- | --- | --- | --- |
| `SensorPreset` | preset table row | `BosonPlus640_50` | Built (3) |
| `SensorResolution` | px, 16 to 4096 per axis | 640×512 | Built (1; clamped setter 3) |
| `SupersampleFactor` (`k`), or `Fidelity` | 1 to 4; Preview, Standard, Reference | 1 (Preview) | Built (3) |
| `FrameRateHz` | 1 to 60 | 30 | Built (3) |
| `bTrimCapture` | bool | on | Built (3) |
| `BaseFOV` | horizontal degrees, 1 to 170 | 50 (from the preset) | Built (1) |
| `Zoom`, `ZoomMin`, `ZoomMax` | ratio, 0.1 to 100; zoom within the limits | 1, 1, 10 | Built (1) |
| `ProviderMode` | stencil, material, zero-touch | stencil | Built (2) |
| `NETD` | K, 0 to 1 | 0.03 (from the preset) | Built (1, display units; K since 3) |
| `NoiseSeed` | 0 to 2^24 - 1 | 0 | Built (3) |
| `Gain` | ratio, 0 to 100 | 1 | Built (1) |
| `Level` | display offset, -1 to 1 | 0 | Built (1) |
| `ThermalSpan` | K, 0.01 to 1000 (interim) | 60 | Built (2) |
| `Palette` | white-hot, black-hot (ironbow in 8) | white-hot | Built (1 as an index; enum since 3) |
| `GainControlMode` | manual, automatic | manual | 8 |
| `RangeRef` (`R_ref`) | m | from preset | 7 |
| `BlurRadiusTexels` | texels | 0.5 | 8 |
| `FPNAmount` | K | 0 | 8 |
| `ResponseTimeConstant` | ms | 10 | 8 |

### 7.2 Runtime control API

Status: Built (Phase 3, checkpoint 5); Sequencer write-through verified by test (Phase 5,
checkpoint 1).

Each parameter has one validated setter, a `BlueprintCallable` function that is also the
property's `BlueprintSetter`, so Blueprint writes go through it. A setter clamps to the
documented range, ignores non-finite input (`FIRParamRange::ClampFinite`), applies on the
next sensor frame, and raises `OnSettingsChanged` when the value changes. Getters are
`BlueprintPure`. Animatable properties are `Interp`, so Sequencer keys them. Sequencer
calls a function named `Set` plus the property name when one exists, which these setters
are (`FTrackInstancePropertyBindings`; the engine writes the property directly only when no
such function exists). `InfraredSensor.Sequencer.Setters` checks that every `Interp`
property of the sensor and the environment has that setter with a parameter of its type,
and that Sequencer's binding code reaches it for float, int32, and enum values. Take
Recorder records `Interp` properties of these types by default (its generic property
recorder), so a take reproduces them. Writes that bypass the setters
(the details panel, Sequencer without a setter) are clamped again when the sensor renders, so
no path reaches the shaders out of range.

Grouped and derived calls: `ApplySensorPreset` (detector format, frame rate, NETD, and
BaseFOV from one preset row; returns false and changes nothing when the row is missing),
`SetFidelity` and `GetFidelity`, `SetZoomLimits`, `GetEffectiveFOV`, and
`GetEffectiveSupersampleFactor` (after the render-pixel cap). The environment has
`SetAmbientTemp` and `SetScenarioProfile`, which during play take effect at once rather than
on the environment's next tick.

`RenderFrameNow(FrameIndex)` (C++) renders one sensor frame for an explicit frame index,
whatever the clock says, and leaves the clock-driven cadence unchanged. The functional tests
use it. The recorder renders through the clock instead (section 6.2); `ResetFrameCadence`
makes the next clock-driven tick render whatever its frame index.

### 7.3 Input bindings

Status: Built (Phase 3, checkpoint 5B) for zoom, gain, level, palette, provider, and active
sensor; gain-control toggle in Phase 8, recording start and stop in Phase 5.

The plugin ships an Enhanced Input mapping context (`IMC_IRSensorDefault`) and input actions;
their default keys are in `asset-reference.md` section 4.2. `UIRSensorInputComponent` ("IR
Sensor Input") connects them to the active sensor's API: add it to any actor in the level.
At BeginPlay it adds the mapping context to the first local player and pushes an input
component of its own onto that player's controller, so it works on a placed actor, a pawn,
or the controller alike. Zoom and gain step multiplicatively and level additively, through
the validated setters (`FIRStep`, unit-tested); palette and provider cycle through their
enums; the next-sensor action makes the next sensor in the world (ordered by name) active
and raises `OnActiveSensorChanged`, which a display widget can follow with `SetSensor`. The
assets are referenced softly and loaded at BeginPlay, so a missing asset disables only its
control, with a warning. Projects can remap keys in the asset, supply their own assets, or
call the API directly.

## 8. Configuration

Status: shared settings built (Phase 3); engine discovery Phase 4; recording and local
settings Phase 5.

### 8.1 Plugin settings

Two `UDeveloperSettings` classes use the engine configuration hierarchy:

- **`UIRSensorSettings`** (`config=Game`, `defaultconfig`): shared project settings, shown
  under Project Settings, Plugins, IR Sensor, and saved to `Config/DefaultGame.ini` in
  section `[/Script/InfraredSensor.IRSensorSettings]`, which is committed. Built
  (checkpoint 5): render-pixel cap (`MaxRenderMegapixels`, 12) and the sensor preset table
  (`SensorPresetTable`, `DT_SensorPresets`). Built (Phase 5, checkpoint 2): `OutputRoot`
  (empty means `Saved/IRRecordings`; a relative path is relative to the project folder;
  recordings stay out of git under `Saved/` or in any folder named `IRRecordings`, both in
  `.gitignore`),
  `WarmupFrames` (30, used by the recorder), `bWriteRadiometric` (on), and `FramesInFlight`
  (4). Built (Phase 5, checkpoint 5): `EncodePreset` (`H264`), `CustomEncodeArguments`, and
  `CustomEncodeExtension` (section 6.5). Default presets are not settings: they are the C++
  property defaults (NFR-8).
- **`UIRSensorLocalSettings`** (`config=EditorPerProjectUserSettings`): machine-local
  settings, shown under Editor Preferences and saved under `Saved/Config`, which is
  git-ignored. `EncoderExecutable` (default `ffmpeg`, looked up on `PATH`). Built (Phase 5,
  checkpoint 5), shown as IR Sensor (Local).

### 8.2 Engine discovery for scripts

The engine-backed gate (`scripts/ci/engine_gate.sh`) locates the engine without a
committed machine path:

1. `UE_ROOT`, if set in the environment, overrides discovery.
2. Otherwise the gate reads `EngineAssociation` from `InfraredSimulator.uproject`. A
   version string (for example `5.5`) resolves through the launcher's registry entry
   `HKEY_LOCAL_MACHINE\SOFTWARE\EpicGames\Unreal Engine\<version>`, value
   `InstalledDirectory`. A GUID (source build) resolves through
   `HKEY_CURRENT_USER\SOFTWARE\Epic Games\Unreal Engine\Builds`.
3. If neither resolves, the gate fails with instructions to set `UE_ROOT`.

Built (Phase 4, checkpoint 1) for Windows. On Linux and macOS the gate requires `UE_ROOT`
(and uses the platform's `Build.sh` and editor binary); discovery through Epic's
`Install.ini` there is a later addition.

`clang-format` is found on `PATH` or through the `CLANG_FORMAT` variable, as already
documented in `standards.md`. Environment variables serve only as optional overrides; no
repository-level environment file is used.

## 9. Presets

Status: Built (Phase 3, checkpoint 5).

### 9.1 Sensor presets

`Plugins/InfraredSensor/Data/Sensors/SensorPresets.csv`, imported into
`DT_SensorPresets` (`FIRSensorPresetRow`). Columns: `Name`, `DetectorX`, `DetectorY`,
`PixelPitchUm`, `FrameRateHz`, `NETD_K`, `HFOVDeg`, `Source`. NETD is the datasheet's upper
bound. A preset is applied by `ApplySensorPreset` or by choosing it in the details panel; it
fills in the parameters once, and they stay individually editable. Pixel pitch is carried
for the optics model (Phase 8). Rows:

| Name | Detector | Frame rate | NETD | HFOV | Source |
| --- | --- | --- | --- | --- | --- |
| Lepton35 | 160×120 | 8.7 Hz | 0.05 K | 57° | Teledyne FLIR Lepton 3/3.5 datasheet |
| BosonPlus640_50 | 640×512 | 30 Hz | 0.03 K | 50° | Boson+ datasheet Rev 114 (Professional grade, ≤30 mK; Industrial ≤20 mK) and Boson+ lens table (9.2 mm, 50°) |
| ZenmuseH30T | 1280×1024 | 30 Hz | 0.05 K | 36° | H30T specifications; HFOV derived from the 45.2° diagonal and 5:4 format |

### 9.2 Fidelity presets

| Name | `k` | Intended use |
| --- | --- | --- |
| Preview | 1 | Live |
| Standard | 2 | Recording |
| Reference | 4 | Recording, highest quality |

The sensor preset sets detector format and optics; the fidelity preset sets render quality.
The two are chosen independently.

## 10. Performance

### 10.1 Cost model

The scene render behind each capture dominates; stage 2 math at detector resolution costs
under about 2 ms even with every Phase 8 effect. Capture cost grows with effective render
pixels (detector pixels times `k^2`) plus a fixed per-view cost, and depends heavily on the
show flags.

Provisional estimates for the reference hardware, made before any measurement. The
measurements below supersede them for the light benchmark scene; the dense-forest column
stays an estimate until the Phase 9 forest variant is measured.
They scale from published UE5 results for the RTX 4060 Laptop GPU at 1080p native (62, 48,
27, and 19 fps across low to cinematic presets in a dense UE5 title), with the beauty view
of the current light test scene at about 12 ms:

| Sensor configuration | Render pixels | Live fps, light scene (untrimmed / trimmed capture) | Live fps, dense forest (trimmed) |
| --- | --- | --- | --- |
| 640×512, `k = 1` | 0.33 MP | about 55 / 73 | about 30 |
| 1280×1024, `k = 1` | 1.3 MP | about 37 / 62 | about 27 |
| 1280×1024, `k = 2` | 5.2 MP | about 16 / 40 | about 18 |
| 1280×1024, `k = 4` | 21 MP | about 5 / 17 | under 10 |

Recording with the beauty view disabled removes the beauty-view cost; the H30T at Standard
fidelity is then estimated at about 25 ms per frame in a dense forest.

#### Phase 3 sign-off measurements (2026-11-01)

Runs `IRBenchmark_20261101-221120` (preset sweep) and `IRBenchmark_20261101-221226`
(resolution sweep): benchmark map `IRBenchmark`, standalone game at 1920×1080, D3D12,
UE 5.5.4, reference hardware (7956 MB dedicated video memory reported) in
maximum-performance power mode, 60 warm-up and 300 measured frames per configuration, the
full Phase 3 pipeline (stages 1 and 2, trimmed capture, environment). The sensor captures on
every frame (section 10.3), so these are worst cases for live use. GPU time covers the whole
frame, beauty view included.

Preset sweep (trimmed):

| Preset | Fidelity | `k` (effective) | Render pixels | GPU median | GPU p95 | Frame median | Texture memory over the smallest |
| --- | --- | --- | --- | --- | --- | --- | --- |
| Lepton35 (160×120) | Preview | 1 | 0.02 MP | 8.76 ms | 11.67 ms | 10.15 ms (99 fps) | 0 MB |
| Lepton35 | Standard | 2 | 0.08 MP | 9.35 ms | 12.80 ms | 10.73 ms | 0 MB |
| Lepton35 | Reference | 4 | 0.31 MP | 8.81 ms | 11.69 ms | 10.18 ms | 2 MB |
| BosonPlus640_50 (640×512) | Preview | 1 | 0.33 MP | 8.84 ms | 11.72 ms | 10.16 ms (98 fps) | 9 MB |
| BosonPlus640_50 | Standard | 2 | 1.31 MP | 8.93 ms | 11.82 ms | 10.15 ms | 17 MB |
| BosonPlus640_50 | Reference | 4 | 5.24 MP | 9.59 ms | 12.47 ms | 10.71 ms | 47 MB |
| ZenmuseH30T (1280×1024) | Preview | 1 | 1.31 MP | 9.04 ms | 11.96 ms | 10.23 ms | 39 MB |
| ZenmuseH30T | Standard | 2 | 5.24 MP | 9.56 ms | 12.50 ms | 10.70 ms (93 fps) | 69 MB |
| ZenmuseH30T | Reference | 3 (cap) | 11.80 MP | 11.08 ms | 14.03 ms | 12.19 ms (82 fps) | 119 MB |

Resolution sweep at `k = 1`, against the checkpoint 2 baseline below:

| Detector | GPU median, untrimmed | GPU median, trimmed | Trim saving | Change since baseline (untrimmed / trimmed) |
| --- | --- | --- | --- | --- |
| 640×512 | 10.83 ms | 8.82 ms | 2.01 ms | +0.71 / +0.11 ms |
| 1280×1024 | 12.86 ms | 8.98 ms | 3.88 ms | +1.89 / +0.12 ms |
| 2560×2048 | 20.54 ms | 10.18 ms | 10.36 ms | +4.68 / +0.67 ms |

Findings:

- **Capture cost.** Trimmed, the capture and both stages cost about 0.18 to 0.29 ms per
  render megapixel (linear fits over the two sweeps); the most expensive combination, the
  H30T at Reference (`k = 3` after the cap), adds 2.3 ms of GPU time over the cheapest.
  Untrimmed costs about 2.0 ms per render megapixel.
- **Change since the baseline.** The trimmed capture moved by at most 0.7 ms, which includes
  stage 2. The untrimmed capture became 0.7 to 4.7 ms more expensive. Candidate causes, not
  separated: the persistent view state required since checkpoint 3 (section 2.2), the HDR
  capture source, and the default field of view changing from 90° to 50° (a different
  view of the map). Only the trimmed capture is used by the sensor; the question is in
  `backlog.md`.
- **Texture memory.** The RHI statistic grows by 32.5 MB per megapixel in the resolution
  sweep and 9.9 MB per render megapixel in the preset sweep. That matches the sensor's own
  targets exactly (8 + 16 + 8 bytes per detector pixel for the signal, radiometric, and
  display targets at `k = 1`; only the 8-byte signal target scales with `k`), so the
  statistic does not include the transient scene textures the renderer allocates per
  frame. The figures are a lower bound: the sensor's persistent targets peak at 119 MB over
  the smallest configuration, at 1.8 GB of 7.96 GB in total. A measurement that includes the
  scene textures is in `backlog.md`.

NFR-3, checked against these runs:

| Requirement | Measured | Result |
| --- | --- | --- |
| Live: Boson+ 640 at Preview with a 1080p beauty view, 20 fps or more (target 30) | 98 fps (frame median 10.16 ms), capturing every frame | Met |
| Recording: H30T at Standard, 5 frames per second or more | 93 fps with the beauty view still rendering (frame median 10.70 ms); recording disables it in Phase 5 | Met |
| The capture renders only what the signal requires | Trimmed show flags, fixed exposure, no bloom (section 2.2); trim saves 2.0 to 10.4 ms | Met |
| Video memory within 8 GB for every preset combination; the cap lowers `k` where needed | The cap lowers the H30T at Reference to `k = 3` (11.80 MP); persistent targets at most 119 MB, the process 1.8 GB; transient scene textures not measured (lower bound) | Met, with the stated limit |

All figures are for the light benchmark scene. Dense scenes are measured in Phase 9.

#### Recording throughput (2026-11-12, Phase 5 acceptance)

NFR-3's recording figure, read from the manifest of a render-mode recording in
Play-in-Editor (`L_InfraredTest`, a landscape level heavier than the benchmark map):
`IR.Record Frames=1800 Fidelity=Standard BeautyView=0` with one sensor at the
`ZenmuseH30T` preset (1280×1024, `k = 2`, 5.24 render megapixels) and two `Lepton35`
sensors at 8.7 Hz also recorded. 1800 frames of the H30T (60 s at 30 Hz) and 522 of each
Lepton were written, none dropped, in 214.6 s of wall-clock time, warm-up excluded: 8.4
output steps per second, 13.3 written frames per second across the three sensors, against
the required 5 (6 minutes for the clip). The session took 15 GB on disk (PNG, EXR, and an
H.264 MP4 of 1.7 MB per sensor).

#### Signal target at 32-bit float (2026-11-12, Phase 5 checkpoint 4)

`IR.Benchmark Presets` before and after the signal target changed from 16-bit to 32-bit
float, in the same session setup (Play-in-Editor in `L_InfraredTest`, 1280×720 viewport,
60 warm-up and 300 measured frames per configuration). Frame time was capped at 16.67 ms in
both runs (cause not recorded), so GPU time and texture memory are compared:

| Preset | Fidelity | `k` | Render MP | Median GPU, 16-bit | Median GPU, 32-bit | Texture memory change |
| --- | --- | --- | --- | --- | --- | --- |
| Lepton35 | Preview to Reference | 1 to 4 | 0.02 to 0.31 | 10.82 to 10.86 ms | 10.88 to 10.92 ms | +3 to +5 MB |
| BosonPlus640_50 | Preview | 1 | 0.33 | 10.85 ms | 10.90 ms | +5 MB |
| BosonPlus640_50 | Standard | 2 | 1.31 | 11.06 ms | 11.17 ms | +13 MB |
| BosonPlus640_50 | Reference | 4 | 5.24 | 12.29 ms | 13.25 ms | +42 MB |
| ZenmuseH30T | Preview | 1 | 1.31 | 11.17 ms | 11.40 ms | +13 MB |
| ZenmuseH30T | Standard | 2 | 5.24 | 12.35 ms | 13.42 ms | +42 MB |
| ZenmuseH30T | Reference | 3 (cap) | 11.80 | 15.95 ms | 16.58 ms | +93 MB |

- Texture memory grows by 8 bytes per render pixel (42 MB at 5.24 MP, 93 MB at 11.80 MP),
  the doubled signal target exactly.
- GPU time grows by up to 1.1 ms at 5.24 render megapixels and 0.6 ms at 11.8 (whose 95th
  percentile fell, 19.69 to 18.83 ms, so the difference there is within run-to-run
  variation); below 1.3 render megapixels by 0.05 to 0.23 ms. One run each, so differences
  under a few tenths of a millisecond are not resolved.
- NFR-3 is unaffected: the H30T at Standard renders at a 13.4 ms median GPU time (about
  75 frames per second), against 5 frames per second required for recording.

#### Measured baseline (2026-10-26)

Run `IRBenchmark_20261026-133336`: benchmark map `IRBenchmark` (engine content, light scene),
standalone game at 1920×1080, D3D12, UE 5.5.4, reference hardware in maximum-performance
power mode. 60 warm-up frames and
301 measured frames per configuration (the runner recorded one extra frame per
configuration in this run; corrected afterwards). GPU time covers the whole frame: the 1080p
beauty view and the sensor capture.

| Detector | Render pixels | GPU median, untrimmed | GPU median, trimmed | Trim saving | Frame median, trimmed |
| --- | --- | --- | --- | --- | --- |
| 640×512 | 0.33 MP | 10.12 ms | 8.71 ms | 1.41 ms | 9.84 ms |
| 1280×1024 | 1.31 MP | 10.96 ms | 8.86 ms | 2.10 ms | 9.98 ms |
| 2560×2048 | 5.24 MP | 15.86 ms | 9.51 ms | 6.35 ms | 10.53 ms |

Checkpoint 2, before the two-stage pipeline. A linear fit over the three resolutions gives a
marginal capture cost of about 1.17 ms per
render megapixel untrimmed and 0.16 ms trimmed. The trimmed capture saves 1.4 ms at 640×512
and 6.4 ms at 2560×2048, the stand-in for 1280×1024 at `k = 2`. In this light scene the
estimates above overstate capture cost several times over; they remain the reference for
dense scenes until the Phase 9 forest variant is measured. Every configuration exceeds the
NFR-3 live floor of 20 fps by a wide margin.

### 10.2 Levers

- Trimmed show flags (section 2.2), the largest single saving.
- Capture only on sensor frame ticks (section 5.1).
- Supersample factor `k`, the main quality-for-cost dial.
- Beauty view disabled during recording.
- Tag minority surfaces only (section 2.3).
- The render-pixel cap for video memory (and, on later engine versions, scene-texture
  extent exclusion).

### 10.3 Benchmark mode

Status: Built (Phase 3: resolution sweep in checkpoint 2, preset sweep and texture memory in
checkpoint 6).

`UIRBenchmarkSubsystem` runs a sweep during play, started from the console. It acts on the
first `UIRSensorComponent` in the world. It refuses to start while fixed-step time is
installed (section 5.2), because it reads frame times from the engine's delta time, which
fixed-step time replaces with the fixed interval (found in Phase 5, checkpoint 1, when a
sweep under `IR.FixedStep 30` reported every frame as 33.33 ms):

- `IR.Benchmark [MeasuredFrames=300] [WarmupFrames=60]`, the resolution sweep: detector
  resolutions 640×512, 1280×1024, and 2560×2048 at `k = 1`, each with the capture untrimmed
  and trimmed. Kept as in the checkpoint 2 baseline so runs stay comparable; 2560×2048 has
  the render pixels of 1280×1024 at `k = 2`.
- `IR.Benchmark Presets [MeasuredFrames=300] [WarmupFrames=60]`, the preset sweep: every row
  of the sensor preset table at Preview, Standard, and Reference fidelity, trimmed. The
  requested and effective `k` are both recorded, so the render-pixel cap is visible (the H30T
  at Reference renders at `k = 3`).
- Per configuration: the warm-up frames are discarded (they also absorb the latency of GPU
  timing), then the measured frames are recorded while the sensor turns through one full
  yaw revolution, stepped per frame so every configuration renders the same views.
- The sensor renders a frame on every engine tick during a run
  (`UIRSensorComponent::SetRenderEveryTick`), so each measured frame includes one capture.
  This is the worst case: at its own frame rate a sensor captures at most that often, so a
  configuration that meets a target here meets it in live use.
- Frame-rate limits (`t.MaxFPS`, `r.VSync`) are lifted during the run and restored after it,
  together with the sensor's preset, resolution, `k`, frame rate, NETD, BaseFOV, trim, and
  world rotation. GPU time is unaffected by frame caps; frame time is not.
- Output in `Saved/IRBenchmarks/`:
  - `IRBenchmark_<time>_frames.csv`, one row per measured frame: `config`, `preset`,
    `k_effective`, `detector_x`, `detector_y`, `trimmed`, `frame`, `frame_ms`, `game_ms`,
    `render_ms`, `gpu_ms`;
  - `_summary.csv`, one row per configuration: `config`, `preset`, `fidelity`, `k_requested`,
    `k_effective`, `detector_x`, `detector_y`, `render_mp`, `trimmed`, `frames`, the medians
    of each time, the 95th-percentile GPU time, and `texture_mb`;
  - `_info.txt`: mode, engine version, RHI, map, viewport size, frame counts, render-pixel
    cap, and the adapter's dedicated video memory. The power mode is recorded by hand.
- `texture_mb` is the texture memory the RHI reports at the end of the configuration
  (`RHIGetTextureMemoryStats`, streaming plus non-streaming, render targets included). It
  covers every texture in the process, so the differences between configurations, not the
  absolute value, show what a sensor's targets and the enlarged scene textures cost.

Runs use the committed benchmark map (`Plugins/InfraredSensor/Content/Maps/IRBenchmark`,
engine content only; a dense forest variant follows in Phase 9), in a standalone game at
1920×1080, with the laptop on mains power in its maximum-performance mode. GPU time is the
cost measure; it covers the whole frame, so the difference between the untrimmed and trimmed
rows is the capture saving. Measured medians replace the estimates in section 10.1.

## 11. Resolution- and range-agnostic strategy

- Detector resolution and render resolution are separate parameters (render = detector
  times `k`). Neither appears as a constant in the math.
- Stage 1 kernels use the render texel size; stage 2 kernels use the detector texel size;
  angular sizes go through the FOV.
- Noise and other per-detector effects are evaluated once per detector on the detector
  grid.
- Display upscaling is a separate widget stage and does not feed back into the model.
- Distance effects use `beta` and `R_ref` only (section 3.6).

## 12. Plugin layout

Built (Phases 1 to 4, and Phase 5 so far):

```
Plugins/InfraredSensor/
  InfraredSensor.uplugin
  Data/Scenarios/ScenarioForest.csv, Data/Sensors/SensorPresets.csv
  Shaders/IRCommon.ush, IRSignal.ush, IRSensor.ush, IRDisplay.ush
  Source/InfraredSensorShaders/
    InfraredSensorShaders.Build.cs
    Private/  InfraredSensorShadersModule.cpp (maps /Plugin/InfraredSensor; PostConfigInit)
  Source/InfraredSensor/
    InfraredSensor.Build.cs
    Public/   InfraredSensorModule.h, InfraredSensorActor.h, InfraredSensorMath.h,
              InfraredScenarioTypes.h, IRMath.h, IRBenchmarkSubsystem.h,
              IRSimClockSubsystem.h, IRSensorComponent.h, IRThermalEnvironment.h,
              IRSensorTypes.h, IRFrameSink.h, IRDisplayWidget.h, IRSensorSettings.h,
              IRSensorInputComponent.h, IRContent.h, IRFixedStepTimeStep.h,
              IRRecordingFormat.h, IRDiskSink.h, IRRecordingSubsystem.h, IREncoding.h,
              IRSensorLocalSettings.h
    Private/  InfraredSensorModule.cpp, InfraredSensorActor.cpp, IRBenchmarkSubsystem.cpp,
              IRSimClockSubsystem.cpp, IRSensorComponent.cpp, IRThermalEnvironment.cpp,
              IRDisplayWidget.cpp, IRSensorSettings.cpp, IRSensorInputComponent.cpp,
              Tests/InfraredSensorMathTests.cpp, Tests/InfraredScenarioTests.cpp,
              Tests/IRMathTests.cpp, Tests/IRSensorControlTests.cpp,
              IRFixedStepTimeStep.cpp, IRRecordingFormat.cpp, IRDiskSink.cpp,
              IRRecordingSubsystem.cpp, Tests/IRAssetTests.cpp,
              Tests/IRFunctionalTests.cpp, Tests/IRSequencerTests.cpp,
              Tests/IRRecordingFormatTests.cpp, IREncoding.cpp,
              IRSensorLocalSettings.cpp, Tests/IREncodingTests.cpp
  Content/
    MPC_IRWorld, M_IRSignal, M_IRSensorStage, M_IRDisplayUI, WBP_IRDisplay,
    Scenarios/DT_Scenario_Forest, Sensors/DT_SensorPresets, Input/IMC_IRSensorDefault,
    Input/IA_IR*, Maps/IRBenchmark
```

Planned:

- Source: none outstanding for Phase 5. The recorder planned as `UIRRecorder` is part of
  `UIRRecordingSubsystem`, which already owned the recording session.
- Content: `MF_IRAuthoredThermal` (Phase 6).
- Module dependencies added as features land: `UMG`, `Slate`, `SlateCore` (built, checkpoint
  4); `DeveloperSettings` (built, 5A); `EnhancedInput` (built, 5B; the plugin descriptor
  declares the Enhanced Input plugin); `MovieScene`, `ImageCore`, `ImageWrapper`,
  `ImageWriteQueue`, `Json`, `LevelSequence` (built, Phase 5). Editor-only integration, if any, goes in a separate `InfraredSensorEditor`
  module.

The UE project (`.uproject`, `Config/`) is at the repository root. The project-level demo
map is local and untracked; the benchmark and functional-test maps are plugin content and
tracked.

## 13. Data and assets convention

UE stores configuration in binary `.uasset` files, which cannot be diffed or reviewed as
text. The source of truth stays in text, and binary assets are kept thin and validated by
automation tests (NFR-8).

- **Scalars and behaviour live in C++.** Component and actor properties, and
  `UDeveloperSettings` classes, hold the authoritative defaults. Material Parameter
  Collections register parameter names only; their stored values are written at runtime.
- **Tables are text-backed.** Tabular data (scenario profiles, sensor presets) is a
  committed CSV, reviewed in pull requests and imported into a DataTable. A test loads the
  DataTable and checks its rows against the CSV.
- **Configuration is text.** Shared settings are committed ini sections; machine-local
  values stay under `Saved/` (section 8).
- **Irreducibly visual assets are minimized, documented, and tested.** Material graphs,
  widgets, input assets, and maps are authored in the editor. Their logic is kept in text
  where possible (the IR math lives in `.ush` files; materials are thin Custom-node
  wrappers), their configuration is recorded in `asset-reference.md`, and load-and-assert
  tests guard them.

## 14. Testing approach

- **Unit tests** (pure C++, `InfraredSensor.*`): FOV, palette and mapping, class lookup
  packing, PCG hash determinism and distribution, Box-Muller statistics, detector
  integration weights, frame-index computation, fixed-step time, time-step-aware filters,
  setter clamping, Sequencer write-through to the setters, preset parsing, recording names,
  `frames.csv`, the 8-bit display value, `manifest.json`, and encoding (presets, argument
  expansion, frame lists, finding the encoder, the manifest's encoding fields; the encoder
  itself runs only in the manual check, since the gate does not assume one).
- **Load-and-assert tests** (editor required, `InfraredSensor.Assets.*`, built in Phase 4):
  default asset paths; `MPC_IRWorld` parameter names; each material's domain, blendable
  location or shading model, exact parameter set, Custom node include, and collection
  references; the display widget; scenario and sensor-preset DataTables against their CSVs;
  input actions and the mapping context. The names come from `IRContent.h`, shared with the
  code. The per-asset checks are listed in `asset-reference.md` section 9.
- **Functional tests** (GPU, `InfraredSensor.Functional.*`, built in Phase 4): each builds
  its scene in a transient game world from C++ and reads the sensor's targets back.
  `ClassMapping`: every stencil class's offset and ID in the signal, ambient plus offset in
  the radiometric output, and the display value in both palettes; a stencil with no row
  reads as class 0; the signal holds each offset exactly as a 16-bit float, within the
  spacing of section 3.1. `MeanUnderK`: at `k` 1 to 4, a quarter-view panel gives the same
  temperature in every detector and the same image mean, with labels from the block centre.
  `Noise`: the same frame index and seed render identically (edges included), the GPU noise
  equals `FIRNoise` for every detector, another frame or seed changes it, and a frame index
  of 2^24 + n renders as n. `SlantRange`: per-pixel range against
  `FIRGeometry::SlantRangeMeters` at zoom 1 and 2, and an empty view at the maximum range.
  `FarRange`: a panel at 50 m, 600 m, 2 km, 20 km, 30 km, and 50 km reads as its own range,
  which checks the correction of the engine's depth decode and the relative range precision
  (section 3.1; `SlantRange` and `FarRange` within 1e-5 of the range or 2 mm).
  `TwoSensors`: two sensors with different settings render their own views into their own
  targets, neither disturbs the other, and both follow an ambient change. `DiskSink`: six
  frames with noise and edges, written through two read-back slots in fixed-step mode, give
  EXR files equal to the radiometric target, PNG files equal to the 8-bit display value,
  one `frames.csv` row each in order, and a complete manifest. `Determinism` (Phase 5): a
  scripted scene (two sensors at 30 and 15 Hz on turning rigs, noise on, a sliding panel
  with edges in view) is recorded twice through the recorder, each run in a new world, in
  fixed-step time, one world tick per step; the PNG and EXR files are byte-identical between
  runs and consecutive EXR frames differ, `frames.csv` is identical and holds frame n at
  simulation time n / rate from 0 after the warm-up (8 frames at 30 Hz, 4 at 15 Hz), the
  fidelity preset applies during the recording and is restored after it, and the time step
  is removed. Only this test ticks its world.
- **Benchmark** (section 10.3): performance figures for NFR-3.
- **Gate.** The engine-backed `pre-push` gate (Phase 4, `ci-plan.md` section 2) compiles the
  editor target and runs the unit, load-and-assert, and functional tests, in about a minute
  on the reference machine (`phase-4-plan.md` section 7). The functional tests are flagged
  `NonNullRHI`: a run with `-nullrhi` leaves them out, so the gate always renders.

## 15. Decisions log

- **2026-10-11** Temperature provider: stencil-class (default) and material-authored
  (override), with a zero-touch fallback. The filter consumes one apparent-temperature input,
  so providers are swappable.
- **2026-10-11** Target engine: UE 5.5 or newer.
- **2026-10-11** Documentation lives as markdown in the repository under `docs/`.
- **2026-10-11** Distance effects are range-agnostic, driven by `beta` and `R_ref`.
- **2026-10-11** Stencil classes are grouped into swappable scenario profiles; classes 4 and
  5 keep stable IDs; class 0 is the default background.
- **2026-10-11** Time of day is modeled by three stateless terms: ambient as master dial,
  instantaneous solar loading, and an analytic diurnal lag. Stateful transient heat
  simulation is out of scope.
- **2026-10-11** Cloud cover is one scalar, `f_cloud = 1 - CloudCover`, scaling both solar
  terms.
- **2026-10-13** Data and assets are text-first; binary assets are thin and validated by
  load-and-assert tests. The Material Parameter Collection registers names only;
  authoritative values are C++ defaults. (Amended 2026-10-20: the collection holds world
  parameters only.)
- **2026-10-13** Scenario profiles are committed CSVs imported into DataTables.
- **2026-10-13** Functional tests use a dedicated committed map; the demo map stays local.
  (Superseded 2026-11-03: the functional tests build a transient world in C++ and need no
  map; the demo map stays local.)
- **2026-10-18** Phase 2 ships the forest profile only; the data path stays profile-generic.
- **2026-10-18** The class lookup is a runtime `N x 1` RGBA 16-bit float texture bound on a
  dynamic material instance, not an MPC array. (Amended 2026-10-20: built and owned by the
  world environment and shared by all sensors.)
- **2026-10-18** Scenario rows use `FIRScenarioClassRow`; solar and inertia fields are added
  with the time-of-day terms.
- **2026-10-18** `ProviderMode` is a hard switch; material-authored surfaces override the
  stencil result per pixel. Blending is deferred.
- **2026-10-18** Custom depth-stencil with stencil is enabled project-wide
  (`r.CustomDepth=3`).
- **2026-10-18** The engine gate takes the engine location from a git-ignored `.env` file.
  (Superseded 2026-10-20 by engine discovery, section 8.2.)
- **2026-10-20** Roadmap revised. Phase 2 closed after the stencil provider. The pipeline
  refactor (Phase 3), the verification gate (Phase 4), and recording (Phase 5) precede the
  remaining providers and the physics, because those build on the two-stage pipeline.
- **2026-10-20** Two-stage pipeline: stage 1 computes the scene signal at render
  resolution; stage 2 applies sensor effects at detector resolution. Rationale:
  supersampling, detector-resolution effects, gain-control reductions, and radiometric
  export all require the split.
- **2026-10-20** Stage 1 carries the temperature offset from ambient, not absolute
  temperature, to stay within 16-bit float precision of the post-processing chain;
  absolute temperature and noise are computed in stage 2 at 32-bit precision. (Since
  2026-11-12 the signal target is 32-bit; the offset scheme stays because the class lookup
  is 16-bit.)
- **2026-10-20** Captures use trimmed show flags (lighting off), fixed exposure, no bloom,
  the "Replacing the Tonemapper" location, `SCS_FinalColorHDR`, scene-texture extent
  exclusion, and per-sensor runtime targets.
- **2026-10-20** Each sensor has its own frame rate and captures only when its frame index
  advances; the output holds between frames.
- **2026-10-20** Noise uses the PCG integer hash seeded by detector, frame index, and seed.
  NETD is a Gaussian standard deviation in kelvin. Rationale: determinism, and the precision
  loss of the float hash at high detector coordinates and long run times.
- **2026-10-20** Recording uses an engine custom time step and an asynchronous disk sink on
  the sensor capture path, with Level Sequences (authored or Take Recorder) as the replay
  format. Movie Render Queue is not used; it remains a future option (section 6.6).
- **2026-10-20** Outputs: PNG display, 32-bit float EXR radiometric frames with class IDs,
  per-frame CSV metadata, and a JSON manifest; video encoding through an external encoder
  configured in plugin settings.
- **2026-10-20** World parameters on `AIRThermalEnvironment` and `MPC_IRWorld`; sensor
  parameters per sensor. Supersedes the single-collection control surface.
- **2026-10-20** Every parameter has one validated setter, is Sequencer-animatable, and has
  optional Enhanced Input bindings.
- **2026-10-20** Settings use `UDeveloperSettings` and the engine configuration hierarchy;
  scripts discover the engine from the project's engine association; environment variables
  are optional overrides only.
- **2026-10-20** Sensor presets come from datasheets as committed CSV; fidelity presets set
  the supersample factor independently.
- **2026-10-20** Detector integration averages temperature until the radiometric model
  exists, then radiance, reproducing sub-pixel hot-target dominance.
- **2026-10-20** New types use the `IR` prefix; `AInfraredSensor` and `FInfraredSensorMath`
  keep their names.
- **2026-10-25** Scene-texture extent exclusion is not used: the per-capture property is
  absent from UE 5.5. The render-pixel cap limits capture memory instead; the property is
  adopted when the minimum engine version rises.
- **2026-10-26** The signal target uses R, G, and B (offset, class ID, range); alpha is
  unused and emissivity is looked up from the class. Rationale: post-process output alpha is
  not reliably written to the capture target, and emissivity is a class property.
- **2026-10-26** Stage 2 is one material with an `OutputMode` parameter and two dynamic
  instances per sensor (radiometric and display), so the two draws of a frame need no
  parameter change between them.
- **2026-10-26** The display output keeps the Phase 2 format (16-bit float target, value
  written unencoded) so the image matches Phase 2 at zero noise; colour management is
  revisited with the display sink.
- **2026-10-26** Slant range uses field-of-view tangents passed by the actor rather than
  view uniforms, so the formula is shared with a unit-tested C++ mirror.
- **2026-10-26** Scene captures keep a persistent view state (`bAlwaysPersistRenderingState`),
  because the engine applies post-process materials only to views with a view state and the
  sensor no longer captures every frame. Found from the UE 5.5 source after the signal
  material was skipped silently.
- **2026-10-26** The display is shown in widgets through `M_IRDisplayUI`, a user-interface
  material that ignores alpha, because stage 2 leaves the display target's alpha at 0 and an
  Image bound to the render target directly drew nothing.
- **2026-10-26** The sensor component creates its own scene capture at BeginPlay rather
  than being one, so its public surface is only sensor parameters and every capture setting
  stays in C++. The cost is no in-editor frustum; the wrapper actor shows an editor-only
  arrow instead.
- **2026-10-26** Default material, collection, and scenario references are set in C++
  constructors, so a newly placed sensor, environment, or display widget works without
  setup; the load-and-assert tests (Phase 4) guard the asset paths.
- **2026-10-26** The display widget finds its sensor by actor tag, or takes the first sensor,
  so a level can show a sensor without Blueprint wiring; `SetSensor` overrides it.
  Nearest-filtered display snaps the UV to detector centres in the material, so one bilinear
  target serves both filters and the filter changes without recreating the target.
- **2026-10-27** The Boson+ 640 preset uses NETD 0.03 K, the Professional-grade bound in the
  Boson+ datasheet; the earlier 0.05 K was not supported by the datasheet. The component's
  defaults follow the default preset (NETD 0.03 K, BaseFOV 50°), checked by a test.
- **2026-10-27** A sensor preset fills in the parameters once; the parameters stay the
  source of truth and stay editable. Fidelity is derived from the supersample factor rather
  than stored, so the two cannot disagree.
- **2026-10-27** Setters clamp and broadcast `OnSettingsChanged`; the render path clamps
  again, because the details panel and Sequencer can write properties directly. The palette
  index became the `EIRPalette` enum.
- **2026-11-01** The input helper pushes its own Enhanced Input component onto the first
  local player's controller rather than using its owner's, so it works on any actor; a
  pawn's own input component exists only while it is possessed. Input assets are soft
  references loaded at BeginPlay, so their absence never fails at startup.
- **2026-11-01** Default keys avoid WASD, the mouse look axes, and the engine's debug keys
  (debug camera on `;`, Gameplay Debugger on `'` and, while it is open, Tab and the numeric
  keypad); level moved to `.` and `,` and next sensor to N after the first build. Held keys
  repeat through a Pulse trigger, so one handler serves wheel notches and key presses alike
  (one step per trigger).
- **2026-11-01** Phase 3 signed off against the measured figures in section 10.1: NFR-3 met
  in the light benchmark scene. Texture memory is reported as a lower bound, because the
  RHI statistic leaves out per-frame scene textures.
- **2026-11-08** Stage 1 corrects the engine's scene depth for the epsilon in its decode
  (section 3.1) instead of accepting a range error that grows with distance (2% at 20 km).
  The epsilon is an engine constant mirrored in `FIRGeometry::EngineDepthEpsilon`; the
  functional test `FarRange` fails if a later engine version changes it.
- **2026-11-03** The sensor capture has no anti-aliasing (section 2.2): it blended class
  IDs, offsets, and ranges at edges. (Amended 2026-11-08: first attributed, from the engine
  source, to TSR jitter; the drift check showed a deterministic post-process blend.)
- **2026-11-03** The GPU functional tests build their scene in a transient, unticked game
  world (`FTestWorldWrapper`) and render frames with `RenderFrameNow`, instead of loading a
  committed map in Play-in-Editor: no binary asset, no Play-in-Editor start-up, and no
  frames rendered other than the ones a test asks for.
- **2026-11-03** Held keys repeat once a second (Pulse interval 1.0, the engine default).
  0.1 s stepped too fast to judge each change; the interval is a property of the mapping
  context, so a project can change it there.
- **2026-11-03** The virtual shader path is mapped by a separate `InfraredSensorShaders`
  module at loading phase PostConfigInit. Mapped from the main module (phase Default), it
  came after the materials had loaded, so each material dropped its include from its cached
  data and edits to the `.ush` files stopped invalidating its shaders (found in the editor
  log during Phase 4 checkpoint 2).
- **2026-11-08** In fixed-step mode simulation time is the step count times the interval,
  starting at 0 when the time step is installed, rather than the world's summed time: exact,
  and a recording's frame indices and noise do not depend on when it started.
- **2026-11-08** The radiometric EXR holds temperature with noise, class ID, and range; its
  A channel is reserved. The noise-free temperature is deferred (`backlog.md`).
- **2026-11-08** Recording is started by `IR.Record` or Blueprint in Play-in-Editor or `-game`;
  its determinism is tested in the gate by recording a scripted scene twice (Phase 5).
- **2026-11-12** The recorder is part of `UIRRecordingSubsystem` rather than a separate
  `UIRRecorder`: the subsystem already owns and ticks the session's sink, and one owner keeps
  a recording and a live capture from running together. It sets the sequence's time
  explicitly on each step, before the actors tick, rather than letting the player advance
  by the fixed delta, so a frame's sequence time is `n / rate` exactly and does not depend
  on the player's accumulated time.
- **2026-11-12** The signal target is RGBA 32-bit float rather than 16-bit, so range keeps a
  relative precision at every distance (NFR-2). The 16-bit target spaced ranges 16 m apart at
  20 to 32 km, too coarse for long-range sensors; the cost is 8 more bytes per render pixel
  (96 MB more at the 12-megapixel cap).
- **2026-11-12** Encoding runs on a background thread after the recording and touches no
  engine object, so play continues and the encoder may outlive the play session; it adds
  its outcome to `manifest.json` when done. The encoder reads the PNG sequence with a start
  number and a frame count rather than a file list, so a sensor with missing frame indices
  (possible only in live captures) is skipped rather than encoded with frames silently
  dropped. FFV1 is written to Matroska, because MP4 cannot hold it.
