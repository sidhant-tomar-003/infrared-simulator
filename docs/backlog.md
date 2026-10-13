# Backlog / future ideas

Candidate features that are not yet scheduled into a phase.

## Deterministic image-based regression tests

Capture a sensor screenshot of a fixed, known scene and assert on the output: pixel
counts or values in defined regions, histogram checks, or expected hot-pixel locations.
This gives deterministic end-to-end validation of the full pipeline (capture, provider,
radiometry, palette), beyond the unit tests and the load-and-assert asset tests.

Requirements to make it reliable:

- A fixed, committed test scene and a stable, scripted camera pose.
- A tolerance model for GPU and driver variation across hardware, so the assertions are
  robust rather than exact-match.
- Baseline images (or baseline statistics) stored for comparison, versioned with care
  given their size.
