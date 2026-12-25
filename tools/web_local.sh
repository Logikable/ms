#!/bin/bash
# Builds the browser site and unpacks it into $1 (with the music, when
# tools/deploy_web.py has encoded it). Serve it with its server side:
#   npx wrangler@4 pages dev <dir> --d1 DB --binding DEV_LOGIN=1 \
#     --binding GOOGLE_CLIENT_ID=local --binding SESSION_KEY=local
# then sign in at /api/auth/dev?account=<name>.
set -euo pipefail
cd "$(dirname "$0")/.."
out=${1:?usage: web_local.sh <dir>}
bazelisk build --config=web //web:site
rm -rf "$out"
mkdir -p "$out"
tar xf "$(bazelisk cquery --config=web --output=files //web:site 2>/dev/null)" -C "$out"
if [[ -d "$HOME/.cache/ms-web-bgm" ]]; then
  ln -s "$HOME/.cache/ms-web-bgm" "$out/bgm"
fi
