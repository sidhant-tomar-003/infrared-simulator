# Backlog / future ideas

Candidate features that are not scheduled into a phase. Scheduled work is in
`requirements.md` section 5.

## Image-based regression tests against baselines

Capture sensor frames of a fixed, committed scene and compare them with stored baselines:
pixel values in defined regions, histogram checks, or expected hot-pixel locations. This
extends the determinism test (rendering the same frame twice gives identical output, Phase
5) to detection of unintended changes across commits.

Requirements to make it reliable:

- A fixed, committed test scene and a scripted camera sequence (the recording path provides
  both).
- A tolerance model for GPU and driver variation, so assertions are robust rather than
  exact-match.
- Baseline images or baseline statistics stored for comparison, versioned with care given
  their size.

## Movie Render Queue adapter

Add the stage 1 signal material to Movie Render Queue's additional post-process materials,
for side-by-side beauty and thermal renders from a cinematic camera. Not used for sensor
output, because the camera path diverges from the capture path, custom passes must be EXR,
and sample accumulation alters the simulated noise statistics (`design.md` section 6.6).

## Dual-appearance authored materials

A shading-model switch so a material-authored surface renders normally in the beauty view
and thermally in the sensor capture, combined with toggling `ThermalMode` around each
capture (`design.md` section 3.3).

## Shadow-aware solar loading

Sample a sun-exposure mask from the engine's lit result so occluded sun-facing surfaces do
not heat (`design.md` section 3.5). Requires lighting and shadows in the capture, which the
trimmed capture disables.

## On-screen display

A camera-style overlay on the display output: palette name, zoom, gain and level, and a
temperature scale bar.

## Live encoding and streaming

Encode the display output in real time (for example with a hardware encoder) or stream
frames over a network interface (for example to robotics middleware) instead of writing
image sequences.

## Recording in packaged builds

Run render mode and the disk sink outside the editor, which needs settings and encoder
discovery that do not depend on editor-only configuration.

## Scene-texture extent exclusion

Set `bExcludeFromSceneTextureExtents` on sensor captures once the minimum supported engine
version includes it, so a capture larger than the beauty view does not enlarge the shared
scene textures (`design.md` section 2.2). UE 5.5 does not have the property.

## Untrimmed capture cost since checkpoint 2

Between the checkpoint 2 baseline and the Phase 3 sign-off the untrimmed capture became 0.7
to 4.7 ms more expensive, while the trimmed capture moved by at most 0.7 ms (`design.md`
section 10.1). Candidate causes are the persistent view state, the HDR capture source, and
the default field of view changing from 90° to 50°. Separating them takes three benchmark
runs, each with one change reverted. It matters only for untrimmed captures, which the
sensor does not use. Phase 4 turned anti-aliasing off in the capture (`design.md` section
2.2); the Phase 3 figures include its cost, which for FXAA at these sizes is expected to be
small, and a re-run of both sweeps would show it.

## Noise-free temperature channel

Write the apparent temperature without noise into the radiometric EXR's reserved A channel
(`design.md` section 6.4), as ground truth for detection and evaluation work. Stage 2
draws into its targets with alpha left at 0, so this needs a third draw per frame with a
noise-free output mode, or a stage 2 material writing several targets. Until then the
noise-free value is recoverable from the recorded frame index and seed (`FIRNoise`), or by
rendering the same take with NETD 0. Phase 8's detector effects (fixed-pattern noise,
detector response) need to settle first what "noise-free" includes.

## Cross-GPU determinism tolerance

NFR-7 asks for output within a documented tolerance across GPUs and drivers. Only the
reference GPU is available, so the tolerance is unmeasured. Measuring it takes the same
recording rendered on a second GPU (or driver version) and a per-channel comparison of the
radiometric frames.

## Gate start-up time

A warm gate run takes about a minute (`phase-4-plan.md` section 7), of which about 30 s
pass in the editor's automation framework between queuing the tests and starting the first
one, with nothing logged. The tests themselves take about 2 s. Finding what the framework
waits for (its search for test workers is a candidate) could halve the gate's duration.

## Video memory including scene textures

The benchmark's `texture_mb` comes from the RHI texture statistics, which leave out the
transient scene textures the renderer allocates per frame, so it measures only the sensor's
own targets. A complete figure for NFR-3 needs a measurement that includes them, for example
the RHI memory dump commands or the GPU vendor's tools, at the largest preset combination.

## Short-range depth offset

With the 32-bit signal target (Phase 5 checkpoint 4), a panel 10 to 600 m from the sensor
reads about 0.8 mm short of its nominal depth, whatever the distance (the functional tests
`SlantRange` and `FarRange`, which allow 2 mm). The test geometry places the face exactly in
32-bit arithmetic, so the offset comes from the mesh, the camera placement, or the depth
path. Candidates to separate: the engine cube's vertex positions, a different mesh (a plane)
at the same distance, and a sensor away from the world origin.
