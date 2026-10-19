# Design

This document describes the architecture and the thermal/sensor model. It is the
technical companion to `requirements.md`.

## 1. High-level architecture

```
  Scene  ->  SceneCaptureComponent2D  ->  Render Target (sensor resolution)
                      |                           |
             temperature provider        IR post-process material
             (stencil / material /                |
              zero-touch)                 +--------------------------+
                                          | 1. apparent temperature  |
                                          | 2. radiance (SB law)     |
                                          | 3. range / atmosphere    |
                                          | 4. MTF blur              |
                                          | 5. noise (temporal+FPN)  |
                                          | 6. AGC                   |
                                          | 7. palette               |
                                          +--------------------------+
                                                     |
                                          UMG widget (upscale to output)
```

The sensor is a reusable C++ actor (`AInfraredSensor`) wrapping the capture component. The
filter is a post-process material plus a Material Parameter Collection (MPC). The
split lets the scene-facing capture and the sensor model evolve independently.

## 2. Post-process access constraint

In UE's deferred renderer, a post-process material can only sample the GBuffer:
base colour, normal, metallic, roughness, specular, scene depth, and custom
depth/stencil. There is no free "temperature" channel. So authored temperature must
be transported into something the post-process can read. That transport choice is
the temperature provider, and it is the main modularity-versus-fidelity lever.

## 3. Temperature providers

All providers output the same thing: a normalized **apparent temperature** per
pixel, in Kelvin or in degrees relative to ambient. Downstream stages do not care
which provider produced it.

### 3.1 Stencil-class provider (default)

- Objects are tagged with a Custom Stencil integer class.
- A lookup table maps each class to `(delta_T_from_ambient, emissivity)`.
- The post-process reads Custom Stencil, looks up the class, and computes
  `T_apparent = T_ambient + delta_T_class`.
- The LUT is held in the MPC (vector array) or a tiny 1D lookup texture.

#### Scenario profiles

The class lookup table is not fixed. It is grouped into **scenario profiles**, each
a dictionary that redefines what the stencil classes mean for a given mission. This
keeps the same sensor usable across very different environments by swapping one data
asset instead of re-authoring the model.

Two slots are reserved and keep the same stencil ID across every profile, so detection
targets stay on consistent IDs across scenarios:

- **Class 4 = warm body** (wildlife, survivor, person in water).
- **Class 5 = hotspot / fire** (flame, smoulder, engine, flare).

Class 0 is the profile's **default background**, used for any untagged surface, so an
untagged scene reads as sensible terrain rather than falling through to the
zero-touch proxy. Classes 1 to 3 and 6 are scenario-specific.

**Forest / wildland (default profile).** Untagged reads as dry/grassy terrain.

| Stencil | Class                        | Typical delta_T vs ambient | Emissivity |
|---------|------------------------------|----------------------------|------------|
| 0       | dry / grassy terrain (bg)    | + small (solar loaded)     | 0.92       |
| 1       | foliage / canopy             | ~0                         | 0.96       |
| 2       | bare soil / rock             | + small                    | 0.90       |
| 3       | water                        | - small                    | 0.96       |
| 4       | warm body (wildlife/person)  | + moderate (skin)          | 0.98       |
| 5       | hotspot / fire               | + large                    | 0.90       |
| 6       | man-made / metal             | variable, low emissivity   | 0.10-0.30  |

**Urban / earthquake disaster relief.** Untagged reads as concrete/rubble; the point
is spotting survivors and fires in a built-up, collapsed environment.

| Stencil | Class                        | Typical delta_T vs ambient | Emissivity |
|---------|------------------------------|----------------------------|------------|
| 0       | concrete / rubble (bg)       | + small (solar loaded)     | 0.92       |
| 1       | asphalt / road               | + moderate (solar loaded)  | 0.93       |
| 2       | void / cavity / shadowed gap | - small (cooler)           | 0.90       |
| 3       | water / leak                 | - small                    | 0.96       |
| 4       | warm body (survivor)         | + moderate                 | 0.98       |
| 5       | hotspot / fire / smoulder    | + large                    | 0.90       |
| 6       | vehicle / structural metal   | variable, low emissivity   | 0.10-0.30  |

**Flood / sea rescue.** Untagged reads as open water; warm bodies stand out strongly
against a cool background.

| Stencil | Class                        | Typical delta_T vs ambient | Emissivity |
|---------|------------------------------|----------------------------|------------|
| 0       | open water (bg)              | - small (cool)             | 0.96       |
| 1       | shore / land                 | + small                    | 0.92       |
| 2       | debris / flotsam             | ~0                         | 0.94       |
| 3       | wet / submerged structure    | - small                    | 0.95       |
| 4       | warm body (person in water)  | + moderate                 | 0.98       |
| 5       | hotspot / engine / flare     | + large                    | 0.90       |
| 6       | boat / hull / metal          | variable, low emissivity   | 0.10-0.30  |

Profiles are implemented as data assets (a `DataTable` of class rows, or a preset of
MPC vector-array values). The active profile is selected on the sensor actor and
populates the `ClassLUT` the material samples, so switching mission type is a
runtime data swap with no material changes. Values above are starting points and are
tuned per profile. Adding a new scenario is adding a new profile asset. Phase 2 authors only the forest /
wildland profile; the remaining profiles are deferred (section 3.5, `requirements.md`
FR-5a).

### 3.2 Material-authored provider (override)

- Scene materials opt in by inheriting a shared base layer that contains a branch:
  when the global MPC flag `ThermalMode` is on, the material goes unlit and writes
  its authored temperature (as a function of ambient) into emissive; otherwise it
  renders normally.
- A dedicated capture pass (or a capture with `ThermalMode` on) reads that emissive
  as the radiometric signal.
- Where present, this overrides the stencil class for those surfaces.

### 3.3 Zero-touch fallback

- For untagged, non-authored surfaces, derive a coarse apparent temperature from the
  GBuffer (ambient baseline plus small modifiers from luminance and roughness).
- Guarantees output on an untouched scene; lowest fidelity.

### 3.4 Solar loading and time of day

A thermal sensor sees emitted heat, not reflected light, so the sun does not appear
as glare or specular highlights. It appears as heating. Three terms sit on top of
the provider's base apparent temperature, and all three are stateless and cheap:

1. **Ambient as master dial.** `T_ambient` is a function of time of day, so one
   control sets the baseline the whole scene sits around (cooler at night, warmer by
   day).

2. **Instantaneous solar loading (directional heating).**
   `dT_solar = f_cloud * S * k_solar_class * max(0, dot(N, L_sun))`
   - `N` is the world normal (available in the GBuffer), `L_sun` the sun direction
     (a parameter, or read from the level's directional light), `S` a solar-intensity
     scalar tied to time of day (0 at night, peak in the afternoon), and
     `k_solar_class` the per-class solar absorptivity. `f_cloud` is the cloud factor
     from item 4.
   - Produces sun-versus-shade differential and the sun-baked false hotspots that
     matter for fire discrimination. Thermal crossover falls out naturally as
     `S` approaches 0, and overcast flattens the differential as `f_cloud` drops.
   - Approximation: with no shadow sample this heats a sun-facing surface even when
     another object occludes it. Optional later refinement is to sample the engine's
     lit result as a sun-exposure mask.

3. **Diurnal thermal lag (thermal inertia), stateless.** Under a daily periodic
   heating cycle, a surface settles into a phase-lagged, amplitude-damped version of
   the forcing, so inertia is modeled per class by a phase lag and an amplitude, both
   derived from one `thermal_inertia_class` value, instead of integrating heat over
   time:
   `T_apparent(t) = T_ambient(t) + dT_class + dT_solar + f_cloud * A_class * daily(t - phi_class)`
   where `daily()` is the normalized diurnal curve, `A_class` the amplitude (low for
   low-mass leaves, high for heat-retaining rock or water), and `phi_class` the lag
   (near zero for thin objects, hours for dense or wet mass). This reproduces the
   afternoon peak, warm water and warm roads at night, and low-mass objects tracking
   air temperature, with no per-frame state.

4. **Cloud cover, stateless.** A single `CloudCover` scalar in [0, 1] (0 clear, 1
   fully overcast) reduces solar heating through a factor `f_cloud = 1 - CloudCover`
   (the curve can be shaped). It multiplies both the instantaneous solar term and the
   diurnal amplitude, so one control covers "less direct sun right now" and "less heat
   banked over the day." Using the same scalar for both reads as "it has been about
   this cloudy on average all day," which is the intended simplification. To decouple
   a clear morning from an overcast afternoon, split it later into a current
   `CloudCover` and a `CloudHistory` scalar feeding the two terms separately. The same
   parameter can later also damp night-time radiative sky cooling, which cloud cover
   physically reduces, once that term exists.

The final apparent temperature feeding section 4 is the provider base plus these
terms. What this deliberately does not model is event-driven thermal history (a
surface shaded by a passing cloud an hour ago, an engine cooling after shutoff, heat
diffusing from a just-ignited fire); that needs a stateful transient simulation and
is out of scope (see requirements section 6).

### 3.5 Phase 2 scope and transport (implementation delta)

Phase 2 implements the provider layer and the test gate: the stencil-class provider
(default), the material-authored override, and the zero-touch fallback, with one
authored scenario profile. The concrete choices for this phase, recorded so later
phases build against them:

- **Scope: one profile.** Only the forest / wildland profile is authored and shipped in
  Phase 2. The data path stays profile-generic (a selectable `DataTable`, not hardcoded
  values), so the urban/earthquake and flood/sea-rescue profiles are a later data
  addition, not a rework. See `requirements.md` FR-5a for the deferral.
- **Provider selection.** `ProviderMode` (MPC scalar) selects the base path: `0`
  stencil, `1` material-authored, `2` zero-touch. Phase 2 uses a hard switch, not a
  blend. Where a surface authors its own temperature (section 3.2), that value overrides
  the stencil-class result; the override is resolved in the post-process, not by
  switching `ProviderMode`.
- **Class lookup transport.** The per-class table is transported to the post-process as
  a small runtime lookup texture rather than an MPC vector array (section 3.1 allowed
  either). `AInfraredSensor` reads the active profile `DataTable` and writes an `N x 1`
  `RGBA16f` texture: `R = DeltaTFromAmbient`, `G = Emissivity`, with `B` and `A` reserved
  for the Phase 3 solar-absorptivity and thermal-inertia terms. The post-process samples
  it at `(CustomStencil + 0.5) / NumClasses`. The texture and its companion `NumClasses`
  are set on a per-capture Material Instance Dynamic, because a Material Parameter
  Collection holds scalars and vectors but not textures; the scalar control dials stay on
  the MPC (FR-17). The texture is created at runtime and is not a committed asset.
- **Row schema.** The profile is a `DataTable` of `FIRScenarioClassRow`
  (`Stencil : int32`, `ClassName : FName`, `DeltaTFromAmbient : float`,
  `Emissivity : float`). The Phase 3 solar/inertia fields are added to the row struct
  when those terms land, which re-imports the CSV and extends the load-and-assert test.
- **Custom stencil.** The stencil provider reads Custom Stencil, so the custom
  depth-stencil pass with stencil is enabled in `Config/DefaultEngine.ini`
  (`r.CustomDepth=3`). Untagged surfaces read Custom Stencil `0`, the profile's default
  background class, so an untagged scene still reads as sensible terrain.
- **Interim display mapping.** Radiance (Stefan-Boltzmann) and the emissivity-weighted
  mapping are Phase 3. In Phase 2 the apparent temperature `T = AmbientTemp + DeltaT`
  is mapped to display relative to ambient through an interim `ThermalSpan` scalar (ambient
  reads mid-gray, and +/- `ThermalSpan`/2 fills the range), then graded by the existing
  `Gain` and `Level`, as a provisional stand-in for radiance. `Emissivity` is authored and carried in the lookup texture in Phase 2 but is
  not consumed until the Phase 3 radiance stage.

## 4. Radiometry and range model

### 4.1 Apparent temperature to radiance

Broadband Stefan-Boltzmann approximation:

```
L_obj = emissivity * sigma * T_apparent^4
```

`sigma` is folded into a single tunable gain, since absolute radiometric units are
not the goal. A linearized form around ambient is available for cheaper math:

```
L_obj ~= L_ambient + k * (T_apparent - T_ambient)
```

### 4.2 Range-driven attenuation and fidelity (unit-agnostic)

Let `d` be scene depth at the pixel. Distance effects are driven by two sensor
parameters: `beta` (atmospheric extinction) and `R_ref` (characteristic sensor
range). Define normalized range `r = d / R_ref`.

- **Atmospheric blend:** `tau = exp(-beta * d)`;
  `L_sensor = tau * L_obj + (1 - tau) * L_path`, where `L_path` is the
  ambient/path radiance. Distant objects wash toward ambient.
- **Contrast falloff:** scene contrast is additionally scaled by a function of `r`
  so a short-range sensor loses detail quickly. For example
  `contrast_scale = exp(-r)` or a configurable curve.
- **Noise growth:** effective NETD scales up with `r`, so far objects are noisier.
- **Blur growth:** MTF blur radius grows with `r` (atmospheric and diffraction
  blur).

Because everything is expressed through `beta` and `R_ref`, a "can't see past ~10 m"
sensor and a "good to kilometres" sensor are the same shader with different
parameter values. No distance constant is baked into the material.

## 5. Sensor effects

- **Temporal noise (NETD):** per-detector random value, reseeded per frame from a
  time parameter, amplitude from the NETD control (and range per 4.2).
- **Fixed-pattern noise:** a static or slowly drifting per-detector offset/gain,
  sampled in sensor-pixel space so it is stable across frames.
- **MTF blur:** separable Gaussian with radius in texel units (`1 / RT_size`),
  optionally angular via FOV, growing with range.
- **Dead/hot pixels, vignetting:** optional, toggleable.

## 6. Tone mapping and palette

- **AGC:** estimate the frame's radiance min/max (or a percentile window) and map to
  0..1. Manual gain/level override available. Min/max estimation can use a cheap
  downsample or a running approximation to stay within budget.
- **Palette:** white-hot (identity), black-hot (invert), and a false-colour ramp
  (for example ironbow) via a 1D gradient texture or analytic ramp. Selected by an
  MPC index.

## 7. Resolution-agnostic strategy

- Render target size is a parameter. The material never references a pixel count.
- Texel size `1 / RT_size` drives every kernel; angular size via FOV where a
  real-world angle matters.
- Noise is one sample per detector at sensor resolution.
- Display upscale is a separate UMG stage with a selectable filter and does not feed
  back into the model.

## 8. Performance strategy

- Dominant cost is the scene re-render from the capture, not the post-process math.
- Levers: capture only needed show-flags, capture on demand versus every frame where
  the use case allows, lower sensor resolution, and standard scalability settings.
- The post-process is cheap at sensor resolution; AGC's min/max pass is the one part
  to keep lightweight (downsample rather than full-resolution reduction).
- Sensor resolution is the primary dial toward the 60 fps target.

## 9. Material Parameter Collection schema (MPC_IRSensor)

| Parameter            | Type   | Meaning                                         |
|----------------------|--------|-------------------------------------------------|
| AmbientTemp          | scalar | Ambient temperature baseline (driven by TimeOfDay) |
| TimeOfDay            | scalar | Master time-of-day; drives ambient and `S`      |
| SunDirection         | vector | Sun direction for solar loading (`L_sun`)       |
| SolarIntensity       | scalar | `S`, solar-loading strength (0 night, peak day) |
| CloudCover           | scalar | 0 clear .. 1 overcast; `f_cloud` scales solar   |
| ThermalMode          | scalar | 0/1 switch for material-authored provider       |
| ProviderMode         | scalar | 0 stencil, 1 material, 2 zero-touch (or blend)   |
| Beta                 | scalar | Atmospheric extinction coefficient              |
| RangeRef             | scalar | Characteristic sensor range `R_ref`             |
| PathRadiance         | scalar | Ambient/path radiance for the distance blend    |
| RadianceGain         | scalar | Folded Stefan-Boltzmann gain                    |
| NETD                 | scalar | Temporal noise amplitude                        |
| FPNAmount            | scalar | Fixed-pattern noise amplitude                   |
| BlurRadiusTexels     | scalar | Base MTF blur radius in texels                  |
| Time                 | scalar | Drives temporal noise                           |
| AGCMode              | scalar | 0 auto, 1 manual                                |
| Gain, Level          | scalar | Manual AGC controls                             |
| PaletteIndex         | scalar | 0 white-hot, 1 black-hot, 2 ironbow, ...        |
| ClassLUT[]           | vector | Per-class: delta_T, emissivity, solar absorptivity, thermal inertia (amplitude + phase) |

`ClassLUT` is populated from the active scenario profile (section 3.1); the profile
itself is a data asset selected on the sensor actor, not an MPC scalar. This table is
the target schema across all phases; the Phase 1 subset is `Time`, `NETD`,
`PaletteIndex`, `Gain`, `Level`. Phase 2 adds `ProviderMode`, `AmbientTemp`, and the interim `ThermalSpan` as live scalars, and
transports `ClassLUT` as a runtime lookup texture on a per-capture material instance
rather than as MPC entries (section 3.5). The MPC asset only registers parameter names; the
authoritative runtime values are the C++ actor defaults (see `asset-reference.md`),
written to the collection each tick.

## 10. Plugin layout

Present (Phase 1):

```
Plugins/InfraredSensor/
  InfraredSensor.uplugin
  Shaders/
    IRPostProcess.ush              IR math: luminance placeholder, palette, noise
  Source/InfraredSensor/
    InfraredSensor.Build.cs
    Public/   InfraredSensorModule.h, InfraredSensorActor.h, InfraredSensorMath.h
    Private/  InfraredSensorModule.cpp, InfraredSensorActor.cpp,
              Tests/InfraredSensorMathTests.cpp
  Content/
    MPC_IRSensor                   parameter collection
    M_IRPostProcess                post-process material (thin Custom-node wrapper)
    RT_IRSensor                    render target
    WBP_IRDisplay                  UI widget
```

The capture actor is the C++ `AInfraredSensor`, not a Blueprint.

Planned (later phases, not yet present): per-provider material functions or `.ush`
modules for apparent temperature, radiance and range, noise, and AGC and palette; a
palette gradient; and the scenario-profile data assets (CSV-backed DataTables, see
section 3.1 and section 11).

Landing in Phase 2: the stencil provider path in `IRPostProcess.ush`, the forest
scenario profile as a CSV-backed `DataTable`
(`Plugins/InfraredSensor/Content/Scenarios/DT_Scenario_Forest`, source
`Plugins/InfraredSensor/Data/Scenarios/ScenarioForest.csv`), the material-authored shared
base layer, and the runtime class lookup texture (section 3.5). Only the forest profile
is authored this phase.

The UE project (the `.uproject` and `Config/`) lives at the repository root. The
project-level demo/test map is not tracked; see `phase-1-plan.md` for the rationale.

## 11. Data and assets convention

UE stores configuration in binary `.uasset` files, which cannot be diffed or reviewed
as text. To keep the project reviewable and verifiable, the source of truth stays in
text and binary assets are kept thin and validated by automation tests.

- Scalars and behaviour live in C++. Actor properties (or a `UDeveloperSettings` /
  `UDataAsset` with C++ defaults) hold the authoritative values. The Phase 1 runtime
  parameters follow this: `AInfraredSensor` writes them to `MPC_IRSensor` each tick, so
  the C++ defaults are authoritative and the MPC asset only registers parameter names.
- Tables are text-backed. Tabular data (the stencil class thermal/emissivity values and
  the scenario profiles) is authored as a committed CSV or JSON, reviewed in pull
  requests, and imported into a UE `DataTable`. The text file is the source of truth;
  the DataTable `.uasset` is a generated import. A test loads the DataTable and checks
  its rows against the committed data.
- Irreducibly visual assets are minimized, documented, and tested. The material graph
  and the UI widget must be authored in the editor. Their logic is kept in text where
  possible (the IR math lives in `IRPostProcess.ush`; the material is a thin
  Custom-node wrapper), their configuration is recorded in `asset-reference.md`, and
  they are guarded by load-and-assert automation tests (per-asset checks are listed in
  `asset-reference.md`).

All asset-loading tests require the editor, so they run in the engine-backed test lane
(see `ci-plan.md`), not the engine-free GitHub-hosted checks.

## 12. Testing approach

- Math-bearing C++ (AGC reduction, range/radiance helpers) gets UE Automation unit
  tests. These need no editor and run in the fast lane.
- Binary assets are validated by load-and-assert automation tests: load the asset and
  assert its contents (for example, `MPC_IRSensor` exposes the expected scalar names;
  `M_IRPostProcess` is Post Process domain and references the MPC; a scenario DataTable
  matches its source CSV). These need the editor (engine-backed lane); the per-asset
  checks are listed in `asset-reference.md`.
- Material and Blueprint behaviour gets Blueprint functional tests in a small,
  dedicated, committed test map (a known stencil scene produces the expected relative
  ordering of pixel values; changing sensor resolution leaves the thermal reading
  unchanged). The Phase 1 demo map is local and untracked, so this functional-test map
  is a separate, minimal map added when functional tests land.
- Phase 1 provides the math unit tests; the asset and functional tests are a tracked
  follow-up.

## 13. Decisions log

- **2026-10-11** Temperature provider: both stencil-class (default) and
  material-authored (override), with a zero-touch fallback. Filter consumes a single
  normalized apparent-temperature input so providers are swappable.
- **2026-10-11** Target engine: UE 5.5 or newer (Substrate available).
- **2026-10-11** Docs live as markdown in the repo under `docs/`.
- **2026-10-11** Distance effects are range-agnostic: driven by `beta` and `R_ref`,
  no hardcoded distances, covering short-range poor sensors to long-range good ones.
- **2026-10-11** Stencil classes are grouped into swappable scenario profiles (forest
  default, urban/earthquake relief, flood/sea rescue). Classes 4 (warm body) and 5
  (hotspot/fire) keep stable IDs across profiles; class 0 is the profile's default
  background, so untagged forest surfaces read as dry/grassy terrain.
- **2026-10-11** Time of day is modeled by three stateless terms: ambient as master
  dial, instantaneous solar loading (sun angle via world normal), and an analytic
  diurnal thermal-lag approximation (per-class phase + amplitude). Fully stateful
  transient heat simulation (event-driven thermal history) is out of scope.
- **2026-10-11** Cloud cover is a single scalar `f_cloud = 1 - CloudCover` scaling
  both solar terms (interpreted as average cloudiness so far in the day), with an
  optional later split into current versus accumulated cloudiness.
- **2026-10-13** Data and assets: source of truth in text (C++ defaults, or CSV/JSON
  imported to DataTables); binary assets are kept thin and validated by load-and-assert
  automation tests. The MPC asset registers parameter names only; authoritative runtime
  values are the C++ actor defaults.
- **2026-10-13** Scenario profiles and class thermal/emissivity values are authored as a
  committed CSV imported into a DataTable; the text file is the source of truth.
- **2026-10-13** Functional tests use a dedicated committed minimal test map; the
  Phase 1 demo map remains local and untracked.
- **2026-10-18** Phase 2 ships the forest / wildland profile only; the data path stays
  profile-generic (a selectable `DataTable`), so urban/earthquake and flood/sea-rescue
  are a deferred data addition tuned after the physics phase (see `requirements.md`
  FR-5a).
- **2026-10-18** The per-class lookup is transported as a runtime `N x 1` `RGBA16f`
  texture on a per-capture Material Instance Dynamic (`R` delta-T, `G` emissivity, `B`/`A`
  reserved for Phase 3), not an MPC vector array. Rationale: it scales to any class count,
  keeps the MPC schema small, and a Material Parameter Collection cannot hold a texture.
  The texture is runtime-generated and not committed.
- **2026-10-18** Scenario rows use `FIRScenarioClassRow` (`Stencil`, `ClassName`,
  `DeltaTFromAmbient`, `Emissivity`). The Phase 3 solar and thermal-inertia fields are
  added when those terms land, accepting one CSV re-import and test extension then rather
  than committing unused columns now.
- **2026-10-18** `ProviderMode` is a hard switch (0 stencil, 1 material, 2 zero-touch) in
  Phase 2; material-authored surfaces override the stencil result in the post-process.
  Blending modes are deferred.
- **2026-10-18** The custom depth-stencil pass with stencil is enabled project-wide in
  `Config/DefaultEngine.ini` (`r.CustomDepth=3`) for the stencil provider.
- **2026-10-18** The engine-backed pre-push gate takes the engine location from a
  git-ignored `.env` (`UE_ROOT`) sourced by `scripts/ci/engine_gate.sh`, with a committed
  `.env.example`; concrete machine paths stay out of version control (see `standards.md`).
