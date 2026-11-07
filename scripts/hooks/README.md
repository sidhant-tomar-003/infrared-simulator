# Git hooks

Version-controlled Git hooks for this repository. They mirror the fast, engine-free CI
checks so problems surface locally, before a commit or push. Full conventions and
troubleshooting are in [`docs/standards.md`](../../docs/standards.md).

## Enable (once per clone)

```
git config core.hooksPath scripts/hooks
```

`core.hooksPath` makes Git run hooks from this folder instead of `.git/hooks`. Because
that also bypasses the hooks `git lfs install` writes into `.git/hooks`, the Git LFS
passthrough hooks here (`post-checkout`, `post-commit`, `post-merge`, and the tail of
`pre-push`) re-delegate to `git lfs` so LFS keeps working.

On Windows the hooks run under the Git for Windows bash shell. `clang-format` must be on
`PATH`, or `CLANG_FORMAT` must point to it. It ships with the Visual Studio "Game
development with C++" workload; the pinned version is recorded in `docs/standards.md`.

## Hooks

| Hook            | Runs                                                              |
| --------------- | ----------------------------------------------------------------- |
| `pre-commit`    | clang-format on staged C/C++, LFS integrity on the staged index.  |
| `pre-push`      | clang-format on all tracked C/C++, LFS integrity, the engine-backed gate (`scripts/ci/engine_gate.sh`: build, then the unit, asset, and GPU functional tests, when engine-relevant files changed), then LFS upload. |
| `post-checkout` | Git LFS passthrough.                                              |
| `post-commit`   | Git LFS passthrough.                                              |
| `post-merge`    | Git LFS passthrough.                                              |

## Bypass

`git commit --no-verify` or `git push --no-verify` skips the hooks. CI runs the same
engine-free checks regardless; it does not run the engine-backed gate, so a push made with
`--no-verify` is not built or tested anywhere.
