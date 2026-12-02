#!/bin/bash
# Builds the browser site and unpacks it into $1 (with the music, when
# tools/deploy_web.py has encoded it), for tools/web_serve.py to serve.
set -euo pipefail
cd "$(dirname "$0")/.."
out=${1:?usage: web_local.sh <dir>}
bazelisk build //web:site
rm -rf "$out"
mkdir -p "$out"
tar xf "$(bazelisk cquery --output=files //web:site 2>/dev/null)" -C "$out"
if [[ -d "$HOME/.cache/ms-web-bgm" ]]; then
  ln -s "$HOME/.cache/ms-web-bgm" "$out/bgm"
fi
