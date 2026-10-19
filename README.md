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

Phases 1 (capture and IR rendering) and 2 (stencil-class provider and forest profile) are
implemented. Phase 3 (pipeline refactor and runtime control) is next. The roadmap is in
`docs/requirements.md` section 5.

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
