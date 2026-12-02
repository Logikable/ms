#!/bin/bash
#
# Builds the Caddy that runs on the box, with the Cloudflare DNS provider and
# the layer4 app (caddy-l4), into ~/.cache/ms-caddy/caddy. caddyserver.com's
# download service refuses caddy-l4, so it's built here with xcaddy. Needs Go.
set -euo pipefail
CADDY_VERSION=v2.11.9
OUT=~/.cache/ms-caddy
mkdir -p "$OUT"
export GOBIN=$OUT/bin
go install github.com/caddyserver/xcaddy/cmd/xcaddy@latest
cd "$OUT"
CGO_ENABLED=0 "$GOBIN/xcaddy" build "$CADDY_VERSION" \
  --with github.com/caddy-dns/cloudflare \
  --with github.com/mholt/caddy-l4 \
  --output "$OUT/caddy"
