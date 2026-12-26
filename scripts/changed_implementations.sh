#!/usr/bin/env bash
# Works out which implementations a pull request touches, by comparing its
# merge commit with that commit's first parent, its base. Writes python and
# cpp, each true or false, to $GITHUB_OUTPUT. Any other event counts as
# touching both, and so does a change to a workflow or to these scripts,
# which the workflow runs, or one that git cannot work out.
#
# Usage: changed_implementations.sh <event name>

set -eu

everything() {
    echo "python=true" >> "$GITHUB_OUTPUT"
    echo "cpp=true" >> "$GITHUB_OUTPUT"
    exit 0
}

event=$1
if [ "$event" != pull_request ]; then
    everything
fi

changed=$(git diff --name-only --no-renames HEAD^1 HEAD) || everything
printf '%s\n' "$changed"

if grep -qE '^(\.github/workflows|scripts)/' <<< "$changed"; then
    everything
fi

changed=$(grep -v '\.md$' <<< "$changed") || true

python=false
cpp=false
grep -qE '^(python/|applications/|data/|pyproject\.toml$|uv\.lock$|\.python-version$)' <<< "$changed" && python=true
grep -q '^cpp/' <<< "$changed" && cpp=true
echo "python=$python" >> "$GITHUB_OUTPUT"
echo "cpp=$cpp" >> "$GITHUB_OUTPUT"
