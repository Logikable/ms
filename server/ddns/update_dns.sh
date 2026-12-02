#!/bin/bash
#
# Keeps play.logikable.com pointing at the box: the box sits on a home
# connection whose public IP can change. Run by ms-ddns.timer every 5 minutes
# with CF_API_TOKEN (DNS edit on logikable.com only) from ~/ms/caddy/env.
set -euo pipefail
# IPv4 only: the box's IPv6 route hangs, and the record is an A record.
ZONE=feb83c676ae428743eb0ff722cfd9c62
NAME=${DDNS_NAME:-play.logikable.com}
API=https://api.cloudflare.com/client/v4/zones/$ZONE/dns_records
AUTH="Authorization: Bearer $CF_API_TOKEN"

ip=$(curl -4 -fsS --max-time 10 https://1.1.1.1/cdn-cgi/trace | sed -n 's/^ip=//p')
if [[ ! $ip =~ ^[0-9]+\.[0-9]+\.[0-9]+\.[0-9]+$ ]]; then
  echo "No public IPv4 address found: '$ip'" >&2
  exit 1
fi
record=$(curl -4 -fsS --max-time 10 -H "$AUTH" "$API?type=A&name=$NAME")
id=$(jq -r '.result[0].id // empty' <<<"$record")
current=$(jq -r '.result[0].content // empty' <<<"$record")
if [[ -z $id ]]; then
  echo "No A record for $NAME" >&2
  exit 1
fi
if [[ $current == "$ip" ]]; then
  exit 0
fi
curl -4 -fsS --max-time 10 -X PATCH -H "$AUTH" -H "Content-Type: application/json" \
  "$API/$id" --data "{\"content\":\"$ip\"}" >/dev/null
echo "$NAME moved from $current to $ip"
