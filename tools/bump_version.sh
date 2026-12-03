#!/bin/bash
# Bumps the game's patch version (src/ms.rc, which the game reads for the
# number in Options) and prints the new one. Run once per work item.
set -euo pipefail
rc="$(dirname "$0")/../src/ms.rc"
v=$(sed -n 's/.*VALUE "ProductVersion", "\([0-9.]*\)".*/\1/p' "$rc")
IFS=. read -r major minor patch <<<"$v"
next="$major.$minor.$((patch + 1))"
sed -i -e "s/\"$v\"/\"$next\"/g" \
  -e "s/VERSION $major, $minor, $patch, 0/VERSION $major, $minor, $((patch + 1)), 0/" "$rc"
echo "$next"
