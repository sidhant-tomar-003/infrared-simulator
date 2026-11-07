<!--
Pull request template. Fill the sections that apply and delete the rest.
Keep the description in the project's empirical register: state what changed and why,
not first- or second-person narration.
-->

## Summary

One or two sentences on what this change does and the motivation.

## Changes

- Key change 1
- Key change 2

## Testing

- [ ] Editor target compiles.
- [ ] Unit tests pass (`InfraredSensor.*`).
- [ ] Load-and-assert asset tests pass (`InfraredSensor.Assets.*`: binary assets consistent with committed text).
- [ ] GPU functional tests pass (`InfraredSensor.Functional.*`: rendered output matches the C++ mirrors).
- [ ] Not applicable (docs-only or config-only change).

<!-- Remove boxes that do not apply. The engine-backed pre-push gate (scripts/ci/engine_gate.sh) builds and tests when the pushed commits change engine-relevant files; tick the boxes it covered. -->

## Notes

- Related phase or requirement (for example FR-9, Phase 6), if any.
- Binary assets touched (`*.uasset` / `*.umap`) and confirmation they are LFS pointers, if any.
- Follow-ups or known gaps.
