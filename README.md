# Infrared Sensor Simulator (UE5)

A modular infrared / thermal sensor simulation for Unreal Engine 5.5+, delivered as
a self-contained plugin. It renders a physically plausible thermal view from any
camera or `SceneCaptureComponent2D` that has scene depth, and exposes the whole
sensor model through runtime parameters.

The long-term target is airborne survey work: a UAV flying thermal reconnaissance
over a forest for wildfire detection, wildlife spotting, and similar tasks.

## Core principles

- **Modular.** The sensor is a drop-in plugin. Apply it to any scene without
  rewriting the scene's materials (a zero-touch default exists), and author more
  detail only where you want it.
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

Planning. See `docs/` for the agreed requirements and design before any code lands.

- `docs/requirements.md` - scope, functional and non-functional requirements, roadmap, acceptance criteria.
- `docs/design.md` - architecture, the thermal and sensor model, parameter schema, plugin layout.

## Target engine

Unreal Engine 5.5 or newer.
