# Infrared Sensor Simulator (UE5)

A modular infrared / thermal sensor simulation for Unreal Engine 5.5+, delivered as a
self-contained plugin. It renders a physically plausible long-wave infrared view from any
rig, with the sensor model exposed through runtime parameters.

The long-term target is airborne survey work: a UAV flying thermal reconnaissance over a
forest for wildfire detection, wildlife spotting, and similar tasks.

## Core principles

- **Modular.** The sensor is a drop-in plugin applied to any scene without rewriting the
  scene's materials (a zero-touch default exists); additional detail is authored only
  where needed. Several sensors can observe one scene at the same time.
- **Unit-agnostic.** No hardcoded resolutions and no hardcoded distances. Detector
  resolution, render quality, and sensor range are parameters. The same math models a
  160×120 sensor and a 1280×1024 one, a sensor that loses fidelity past ten metres and one
  usable to kilometres.
- **Parameter-driven.** World conditions are shared; each sensor has its own parameters,
  changeable at runtime through a validated API, input bindings, or Sequencer.
- **Reproducible.** A simulation clock drives everything time-dependent. Live preview runs
  in real time; recordings replay a flight at fixed time steps, independent of render
  speed, and produce identical output on every run.

## Status

Phases 1 (capture and IR rendering), 2 (stencil-class provider and forest profile), and 3
(two-stage pipeline, sensor component and world environment, runtime control, presets, and
benchmark) are complete; the Phase 3 sign-off is in `docs/phase-3-plan.md` section 6.
Phase 4 (the engine-backed verification gate) is next. The roadmap is in
`docs/requirements.md` section 5.

## Using the plugin

1. Place an **IR Thermal Environment** in the level. It holds the ambient temperature and
   the scenario profile (forest by default).
2. Place an **IR Sensor**, or add an **IR Sensor** component to any rig. It looks along +X;
   choose a sensor preset and fidelity in its details.
3. Tag surfaces with Render CustomDepth Pass and a Custom Stencil class from the scenario
   profile (`docs/design.md` section 3.2). Untagged surfaces read as the background class.
4. Show the output: create `WBP_IRDisplay` and add it to the viewport (it finds the first
   sensor, or one by actor tag).
5. Optional live controls: add an **IR Sensor Input** component to any actor (default keys
   in `docs/asset-reference.md` section 4.2).

Everything is also controllable from Blueprint and C++ through the sensor's validated
setters (`docs/design.md` section 7.2). The project needs `r.CustomDepth=3` (custom depth
with stencil), as set in this project's `Config/DefaultEngine.ini`.

- `docs/requirements.md` - scope, functional and non-functional requirements, roadmap, acceptance criteria.
- `docs/design.md` - architecture, the thermal and sensor model, recording, parameters, performance, plugin layout.
- `docs/phase-1-plan.md` - Phase 1 implementation plan and as-built notes (historical).
- `docs/phase-3-plan.md` - Phase 3 checkpoint plan and status.
- `docs/ci-plan.md` - CI/CD plan.
- `docs/standards.md` - coding, commit, LFS, and CI conventions and the per-check reference.
- `docs/asset-reference.md` - as-built configuration of the binary assets.
- `docs/backlog.md` - candidate future features, not yet scheduled.

## Target engine

Unreal Engine 5.5 or newer.
