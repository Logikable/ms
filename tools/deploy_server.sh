#!/bin/bash
#
# Builds the multiplayer server and puts it on the box:
#
#   tools/deploy_server.sh
#
# The server is drained before it's replaced: it stops taking connections and
# disconnects every player with a maintenance notice, so any running fight is
# cut short. The binary is statically linked, so the box's glibc needn't match
# the build machine's.
#
# The deploy isn't finished until a client built from this tree can connect. An
# out-of-date server rejects every client, which only shows in the server's
# own log, so the check runs here every time.
set -euo pipefail

HOST=${MS_SERVER_HOST:-play.logikable.com}
SSH_PORT=${MS_SERVER_SSH_PORT:-21967}
LOGIN=${MS_SERVER_USER:-logikable}
REMOTE=$LOGIN@$HOST
# scp reads an IPv6 host's colons as the path separator unless bracketed.
if [[ $HOST == *:* ]]; then
  SCP_REMOTE="$LOGIN@[$HOST]"
else
  SCP_REMOTE=$REMOTE
fi
SSH="ssh -p $SSH_PORT $REMOTE"

cd "$(dirname "$0")/.."
# Caddy holds the public port in front of the server (server/caddy).
CADDY_BIN=~/.cache/ms-caddy/caddy
[[ -x $CADDY_BIN ]] || server/caddy/build_caddy.sh
DNS_TOKEN_FILE=~/.config/ms/cloudflare_dns_token
# The stamp the browser game deploys with too (tools/deploy_web.py).
STAMP="--define=MULTIPLAYER_STAMP=$(python3 tools/multiplayer_stamp.py)"
bazelisk build "$STAMP" //server:ms_server_static //server:probe_static
# The static binaries are built in their own configuration, so their paths
# come from Bazel rather than bazel-bin.
SERVER_BIN=$(bazelisk cquery "$STAMP" --output=files //server:ms_server_static \
  2>/dev/null | tail -1)
PROBE_BIN=$(bazelisk cquery "$STAMP" --output=files //server:probe_static \
  2>/dev/null | tail -1)

echo "Sending the server to $REMOTE"
# Without lingering, the service stops when the last login session ends, so
# the deploy's own SSH session ending would stop it.
$SSH 'mkdir -p ~/ms ~/ms/logs ~/ms/caddy ~/.config/systemd/user && loginctl enable-linger'
scp -q -P "$SSH_PORT" "$SERVER_BIN" "$SCP_REMOTE:ms/ms_server.new"
scp -q -P "$SSH_PORT" "$PROBE_BIN" "$SCP_REMOTE:ms/probe.new"
scp -q -P "$SSH_PORT" server/ms-server.service \
  "$SCP_REMOTE:.config/systemd/user/ms-server.service"
scp -q -P "$SSH_PORT" server/caddy/ms-caddy.service \
  "$SCP_REMOTE:.config/systemd/user/ms-caddy.service"
scp -q -P "$SSH_PORT" server/caddy/caddy.json "$SCP_REMOTE:ms/caddy/caddy.json"
$SSH 'mkdir -p ~/ms/ddns'
scp -q -P "$SSH_PORT" server/ddns/update_dns.sh "$SCP_REMOTE:ms/ddns/update_dns.sh"
scp -q -P "$SSH_PORT" server/ddns/ms-ddns.service server/ddns/ms-ddns.timer \
  "$SCP_REMOTE:.config/systemd/user/"
if ! $SSH 'cmp -s - ~/ms/caddy/caddy' < "$CADDY_BIN"; then
  scp -q -P "$SSH_PORT" "$CADDY_BIN" "$SCP_REMOTE:ms/caddy/caddy.new"
fi
# The token goes over stdin, so it never appears on a command line.
$SSH 'umask 077; sed "s/^/CF_API_TOKEN=/" > ~/ms/caddy/env' \
  < "$DNS_TOKEN_FILE"

$SSH 'set -e
  systemctl --user daemon-reload
  systemctl --user stop ms-server 2>/dev/null || true
  mv ~/ms/ms_server.new ~/ms/ms_server
  mv ~/ms/probe.new ~/ms/probe
  chmod +x ~/ms/ms_server ~/ms/probe
  if [ -f ~/ms/caddy/caddy.new ]; then
    systemctl --user stop ms-caddy 2>/dev/null || true
    mv ~/ms/caddy/caddy.new ~/ms/caddy/caddy
    chmod +x ~/ms/caddy/caddy
  fi
  systemctl --user enable ms-caddy
  systemctl --user restart ms-caddy
  systemctl --user enable --now ms-server
  chmod +x ~/ms/ddns/update_dns.sh
  systemctl --user enable --now ms-ddns.timer
  sleep 1
  systemctl --user is-active ms-server ms-caddy'

# The probe sent above is built from this tree, so the box can ask for us.
echo "Asking the server whether this build can play"
if ! $SSH "~/ms/probe --action=check --host=::1 \
    --port=${MS_SERVER_PORT:-21711} --seconds=15"; then
  echo
  echo "DEPLOY FAILED: the server will not take a client built from this tree."
  echo "The stamps above have to match. Both come from this tree"
  echo "(tools/multiplayer_stamp.py), so a mismatch means the box is running"
  echo "an older build than this one -- deploy again, or check what landed."
  exit 1
fi

# A browser offers HTTP/2 when it opens TLS, and the server only speaks the
# HTTP/1.1 WebSocket upgrade, so Caddy must pick http/1.1 (caddy.json).
echo "Checking the browser's TLS port picks HTTP/1.1"
for attempt in $(seq 30); do
  ALPN=$(echo | timeout 10 openssl s_client -connect play.logikable.com:21711 \
    -servername play.logikable.com -verify_return_error -alpn h2,http/1.1 \
    2>/dev/null | sed -n 's/^ALPN protocol: //p')
  [[ $ALPN == http/1.1 ]] && break
  # A first deploy waits for its certificate, which took 2 minutes once.
  sleep 10
done
if [[ $ALPN != http/1.1 ]]; then
  echo "DEPLOY FAILED: TLS on 21711 picked '${ALPN:-nothing}', not http/1.1:"
  echo "browsers can't play. See ms-caddy's log on the box."
  exit 1
fi

echo "Running. Its log:  ssh -p $SSH_PORT $REMOTE journalctl --user -u ms-server -f"
echo "Every run is also kept in ~/ms/logs on the box."
