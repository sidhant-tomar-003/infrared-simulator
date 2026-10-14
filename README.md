# Infrared Sensor Simulator (UE5)

A modular infrared / thermal sensor simulation for Unreal Engine 5.5+, delivered as
a self-contained plugin. It renders a physically plausible thermal view from any
camera or `SceneCaptureComponent2D` that has scene depth, and exposes the whole
sensor model through runtime parameters.

The long-term target is airborne survey work: a UAV flying thermal reconnaissance
over a forest for wildfire detection, wildlife spotting, and similar tasks.

## Core principles

- **Modular.** The sensor is a drop-in plugin applied to any scene without rewriting
  the scene's materials (a zero-touch default exists); additional detail is authored
  only where needed.
- **Unit-agnostic.** No hardcoded resolutions and no hardcoded distances. Sensor
  resolution and sensor range are both parameters. The same math models a 640x480
  sensor and a 4K one, a sensor that loses fidelity past ten metres and one that is
  usable to kilometres.
- **Parameter-driven.** Every runtime knob (ambient temperature, zoom, range,
  noise, palette, gain) lives in a Material Parameter Collection so Blueprint and
  UI can drive it live.
- **Performance-minded.** Target 60 fps, with sensor resolution as the primary
  cost dial.

## Status

Phase 1 (capture and IR rendering) is implemented. The `docs/` folder holds the
requirements, design, and phase plans.

- `docs/requirements.md` - scope, functional and non-functional requirements, roadmap, acceptance criteria.
- `docs/design.md` - architecture, the thermal and sensor model, parameter schema, plugin layout.
- `docs/phase-1-plan.md` - Phase 1 implementation plan and as-built notes.
- `docs/ci-plan.md` - CI/CD plan.
- `docs/standards.md` - coding, commit, LFS, and CI conventions and the per-check reference.
- `docs/asset-reference.md` - as-built configuration of the binary assets.
- `docs/backlog.md` - candidate future features, not yet scheduled.

## Target engine

Unreal Engine 5.5 or newer.
