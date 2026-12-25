#!/bin/bash
# Bumps the game's patch version (src/version.txt, the number Options shows)
# and prints the new one. Run once per work item.
set -euo pipefail
file="$(dirname "$0")/../src/version.txt"
IFS=. read -r major minor patch <"$file"
echo "$major.$minor.$((patch + 1))" | tee "$file"
