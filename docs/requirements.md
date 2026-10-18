# Requirements

## 1. Overview

Simulate an infrared / thermal sensor in Unreal Engine 5.5+ as a modular
post-process filter. The filter consumes a rendered scene plus scene depth and
produces a thermal image that behaves like a real long-wave IR (LWIR) camera:
objects read by apparent temperature, distant features wash toward ambient, and
the image carries sensor artefacts (noise, blur, limited range) that are fully
parameterized.

### Primary use cases

- UAV wildfire detection: spot hot pixels and heat gradients against a cool forest
  canopy from altitude.
- Wildlife survey: warm bodies against a cooler background.
- General sensor prototyping: dial a sensor from "cheap and short-ranged" to
  "high-end and long-ranged" and compare.

## 2. Functional requirements

### 2.1 Capture and framing

- **FR-1** Render the sensor view through a `SceneCaptureComponent2D` into a render
  target whose resolution is a parameter (default 640x480), not a constant.
- **FR-2** Drive field of view from zoom: `FOV = base_FOV / zoom_factor`. Support a
  zoom range of at least 1x to 10x, parameterized so the range itself is not fixed.
- **FR-3** Expose the sensor as a reusable actor/component that can be attached to
  any camera rig, including a future UAV pawn.

### 2.2 Thermal signal (temperature providers)

The filter reads a single normalized "apparent temperature" per pixel. How that
value is produced is pluggable. Two providers are required:

- **FR-4 (stencil-class provider, default).** Objects are tagged with a Custom
  Stencil class (for example: foliage, terrain, water, warm body, hotspot/fire,
  man-made metal). Each class maps through a lookup table to an apparent temperature
  expressed relative to ambient, plus an emissivity. Light authoring, stays modular.
- **FR-5 (material-authored provider, override).** Materials that opt in output
  their own authored temperature via a shared base layer and a global "thermal mode"
  switch. Used where per-material or intra-mesh detail matters. Overrides the stencil
  class for tagged surfaces.
- **FR-5a (scenario profiles).** The stencil-class lookup table is grouped into
  selectable scenario profiles, each a dictionary defining the per-class
  temperatures and emissivities for a mission type. At minimum: forest/wildland
  (default), urban/earthquake relief, and flood/sea rescue. Each profile sets the
  default background class used for untagged (stencil 0) surfaces. The warm-body and
  hotspot/fire classes keep stable stencil IDs across all profiles so detection
  targets stay consistent. Profiles are swappable at runtime and adding a scenario
  means adding a profile asset, not changing the material. Phase 2 authors only the
  forest / wildland profile; the urban/earthquake and flood/sea-rescue profiles remain
  required but are deferred until after the radiometry and time-of-day phase, when the
  class values can be tuned against real parameters and test maps. The data path is
  profile-generic, so adding them is a data task, not a rework.
- **FR-6 (zero-touch fallback).** When no stencil tagging or profile is in use and a
  surface has no authored temperature, derive a coarse apparent temperature from the
  GBuffer so the filter still produces output on an untouched scene. Lowest fidelity.
- **FR-7** Ambient temperature is a single global parameter. All class and material
  temperatures are expressed relative to it, so changing ambient shifts the whole
  scene coherently.

### 2.3 Radiometry and range

- **FR-8** Convert apparent temperature to in-band radiance using a
  Stefan-Boltzmann broadband approximation (`L proportional to emissivity * T^4`),
  with the option to linearize around ambient for cheaper math.
- **FR-9 (range-agnostic).** Model distance effects using scene depth, driven by
  sensor range parameters rather than fixed distances:
  - Atmospheric attenuation: transmittance `tau(d) = exp(-beta * d)`, blending the
    object radiance toward a path/ambient radiance as range grows.
  - Fidelity falloff scaled against a characteristic sensor range `R_ref`: contrast
    loss, rising noise, and growing blur all increase with `d / R_ref`.
  - By setting `beta` and `R_ref`, the same model represents a poor sensor that
    loses usable fidelity past roughly ten metres and a high-end sensor usable to
    kilometres. No distance is hardcoded.
- **FR-9a (solar loading).** Apply directional solar heating on top of the base
  apparent temperature: `dT_solar = S * k_solar_class * max(0, dot(N, L_sun))`,
  using the world normal, a sun direction, a time-of-day solar-intensity scalar `S`,
  and a per-class solar absorptivity. This produces sun-versus-shade differential and
  sun-baked false hotspots, and yields thermal crossover as `S` approaches 0.
- **FR-9b (diurnal thermal lag).** Model thermal inertia analytically (stateless) as
  a per-class phase lag and amplitude derived from a thermal-mass parameter, so the
  scene shows an afternoon temperature peak, heat retention in water and dense mass
  overnight, and low-mass surfaces tracking air temperature, without any per-frame
  state.
- **FR-9c (time of day).** A single time-of-day control drives ambient temperature
  and the solar-intensity scalar together, so moving through the day updates the
  whole thermal scene coherently.
- **FR-9d (cloud cover).** A single cloud-cover parameter in [0, 1] scales solar
  heating (both the instantaneous term and the diurnal amplitude) via a factor
  `f_cloud = 1 - CloudCover`, representing the average reduction in sun heating up to
  that point in the day. Overcast correctly flattens the sun/shade differential.
  Optionally splittable later into current versus accumulated cloudiness.

### 2.4 Sensor effects

- **FR-10** Temporal noise parameterized by a noise-equivalent temperature
  difference (NETD) style control, generated per detector at sensor resolution.
- **FR-11** Fixed-pattern noise (spatial, slowly varying or static per detector).
- **FR-12** Optical/detector blur (an MTF-style Gaussian), with radius expressed in
  texel or angular units so it is resolution-agnostic, and allowed to grow with
  range per FR-9.
- **FR-13** Optional artefacts: dead/hot pixels and vignetting, each toggleable.

### 2.5 Tone mapping and display

- **FR-14** Automatic gain control (AGC): map the frame's radiance range to display
  0..1, with manual gain/level override.
- **FR-15** Palettes: white-hot, black-hot, and at least one false-colour ramp
  (for example ironbow), switchable at runtime.
- **FR-16** UI widget that displays the render target, upscaled from sensor
  resolution to the output resolution, with the upscale filter selectable
  (nearest for a raw look, bilinear for a smoothed look).

### 2.6 Control surface

- **FR-17** All runtime parameters are exposed through a single Material Parameter
  Collection and are settable from Blueprint and UI at runtime.

## 3. Non-functional requirements

- **NFR-1 (resolution-agnostic).** All spatial math is expressed in normalized UV,
  texel (`1 / RenderTargetSize`), or angular (via FOV) units. No pixel count appears
  as a constant. Noise is one sample per detector at sensor resolution; display
  upscale is a separate stage.
- **NFR-2 (range-agnostic).** All distance math is expressed relative to sensor
  range parameters. No absolute distance is baked in.
- **NFR-3 (performance).** Target 60 fps. Sensor resolution is the main cost dial.
  The scene re-render triggered by the capture is the dominant cost, so capture
  configuration (trimmed show-flags, capture-on-demand where possible, scalability)
  is where optimization effort goes, not the post-process math.
- **NFR-4 (modularity/portability).** Shipped as a plugin that drops into any UE
  5.5+ project. The zero-touch provider guarantees output without scene authoring.
- **NFR-5 (code quality).** C++ follows Epic's coding standard, and math-bearing code
  is covered by automated tests.

## 4. Acceptance criteria (Phase 1)

- The sensor renders to a configurable-resolution render target and displays in a UI
  widget, upscaled, with no resolution constant anywhere in the math.
- Zoom changes FOV by the documented formula across a parameterized range.
- Output is monochrome thermal with a working white-hot / black-hot switch and at
  least a basic thermal ramp.
- Temporal noise is present and scales with a range parameter.
- Changing sensor resolution changes cost and sharpness but not the look of the
  model (same scene reads the same thermally).

## 5. Roadmap

Phases are ordered so each one produces something runnable. The original Phase 1
brief is kept but reframed to be unit-agnostic.

### Phase 1: Capture and IR rendering

1. `SceneCaptureComponent2D` setup rendering to a render-target asset at a
   configurable resolution (default 640x480).
2. FOV/zoom control via `FOV = base_FOV / zoom_factor`, parameterized range.
3. IR post-process material: desaturate to monochrome, white-hot/black-hot switch,
   basic thermal grading, Material Parameter Collection for runtime control.
4. Noise generation: per-detector temporal noise scaled by range, with temporal
   variation.
5. Display: UI widget showing the render target, upscaled to output resolution with
   a selectable filter.

### Phase 2: Temperature providers

- Stencil-class provider and its lookup table, with a documented class convention.
- Material-authored provider (shared base layer plus thermal-mode switch) and the
  override rules.
- Zero-touch GBuffer fallback.
- The forest / wildland scenario profile and its class values as a committed CSV
  imported into a DataTable (text is the source of truth). The data path is
  profile-generic; additional profiles are deferred (see FR-5a).
- Pre-push test gate: build-compiles check, math unit tests, and load-and-assert
  asset-consistency tests (see `ci-plan.md` and `asset-reference.md`).

### Phase 3: Radiometry, range, and time of day

- Stefan-Boltzmann radiance mapping and emissivity.
- Atmospheric attenuation and range-driven fidelity falloff (contrast, noise, blur)
  against sensor range parameters.
- Solar loading (sun-angle heating) and the analytic diurnal thermal-lag model, with
  a single time-of-day control driving ambient and solar intensity.

### Phase 4: Sensor realism

- Fixed-pattern noise, dead/hot pixels, vignetting, AGC, additional palettes.

### Phase 5: Performance and platform pass

- Capture-cost reduction, scalability, profiling toward the 60 fps target.

### Phase 6: UAV / scene integration

- Drone pawn, forest/survey test scene, mission-style camera control.

## 6. Out of scope

- Full per-band Planck integration and radiometric calibration to a specific real
  sensor. A broadband approximation is used instead.
- Multi-spectral or SWIR/MWIR-specific behaviour. Target band is LWIR.
- Real atmospheric models (MODTRAN-style). A single-coefficient attenuation is used.
- Fully stateful transient heat simulation (event-driven thermal history such as a
  recently shaded surface, an engine cooling after shutoff, or heat diffusing from a
  just-ignited fire). The analytic diurnal model approximates the typical daily cycle
  instead.
