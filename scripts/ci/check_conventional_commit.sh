#!/usr/bin/env bash
#
# Validate a single subject line against the Conventional Commits format.
#
#   check_conventional_commit.sh "feat(sensor): add gain response curve"
#
# Non-retroactive by design: CI invokes this only with the pull request title, so
# existing history is never scanned. Format reference: docs/standards.md
# (section: Commit messages).
set -euo pipefail

subject="${1:-}"
if [ -z "$subject" ]; then
  echo "ERROR: no subject provided to check." >&2
  exit 2
fi

# GitHub's auto-generated merge and revert subjects are accepted unchanged.
case "$subject" in
  "Merge "* | "Revert "*)
    echo "conventional-commit: merge/revert subject accepted."
    exit 0
    ;;
esac

types='feat|fix|docs|style|refactor|perf|test|build|ci|chore|revert'
regex="^(${types})(\([a-z0-9._-]+\))?(!)?: .+"

if [[ "$subject" =~ $regex ]]; then
  if [ "${#subject}" -gt 72 ]; then
    echo "ERROR: subject exceeds 72 characters (${#subject}): '$subject'" >&2
    exit 1
  fi
  echo "conventional-commit: OK."
  exit 0
fi

echo "ERROR: subject does not follow Conventional Commits:" >&2
echo "  '$subject'" >&2
echo "  expected: <type>(<optional-scope>)!: <description>" >&2
echo "  types:    ${types//|/, }" >&2
echo "  example:  feat(sensor): add gain response curve" >&2
exit 1
