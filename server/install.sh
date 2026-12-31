#!/bin/bash
# Installs or updates the dashboard helper on Unraid. Paste this in the Unraid terminal:
#   curl -fsSL https://raw.githubusercontent.com/chonzytron/unraid-esp32-s3/main/server/install.sh | bash
# Settings go before "bash", for example:  ... | IGNORE="Parity 2,radarr" bash
#   PORT    the port the screen asks on (8788)
#   IGNORE  drives or containers never to flag
#   HDD_HOT, HDD_MAX, SSD_HOT, SSD_MAX   temperature limits in Celsius (45, 55, 60, 70)
# Remove it with:  docker rm -f unraid-dash unraid-dash-gate; rm -r /mnt/user/appdata/unraid-dash
main() {  # a function, so nothing runs until the whole script has arrived
set -e
PORT="${PORT:-8788}"
DIR=/mnt/user/appdata/unraid-dash
IMG=python:3.13-alpine
SRC=https://raw.githubusercontent.com/chonzytron/unraid-esp32-s3/main/server/server.py
[ -f /var/local/emhttp/var.ini ] || { echo "This isn't an Unraid server: /var/local/emhttp/var.ini is missing."; exit 1; }
mkdir -p "$DIR"
HERE="$(dirname "${BASH_SOURCE[0]:-/nowhere/x}")"
if [ -f "$HERE/server.py" ]; then cp "$HERE/server.py" "$DIR/server.py"
else curl -fsSL "$SRC" -o "$DIR/server.py.new" && mv "$DIR/server.py.new" "$DIR/server.py"; fi
mkdir -p /tmp/notifications/unread /run/unraid-dash
docker rm -f unraid-dash unraid-dash-gate >/dev/null 2>&1 || true
LOCK="--restart unless-stopped --read-only --cap-drop ALL --security-opt no-new-privileges --memory 96m --pids-limit 64 --log-opt max-size=1m --log-opt max-file=1"
# Reads container names from Docker. Has no network at all.
docker run -d --name unraid-dash-gate --network none $LOCK \
  -v "$DIR/server.py:/server.py:ro" -v /var/run/docker.sock:/var/run/docker.sock:ro \
  -v /run/unraid-dash:/run/dash "$IMG" python /server.py gate >/dev/null
# Answers the screen. Has no access to Docker, and every mount is read-only.
docker run -d --name unraid-dash -p "$PORT:8788" $LOCK \
  -e IGNORE="${IGNORE:-}" -e HDD_HOT="${HDD_HOT:-45}" -e HDD_MAX="${HDD_MAX:-55}" -e SSD_HOT="${SSD_HOT:-60}" -e SSD_MAX="${SSD_MAX:-70}" \
  -v "$DIR/server.py:/server.py:ro" -v /var/local/emhttp:/host/emhttp:ro \
  -v /tmp/notifications:/host/notifications:ro -v /sys:/host/sys:ro \
  -v /etc/localtime:/etc/localtime:ro -v /run/unraid-dash:/run/dash:ro "$IMG" python /server.py web >/dev/null
sleep 6
if curl -fsS "http://127.0.0.1:$PORT/status" | grep -q '"v":1'; then
  ADDR="$(ip -4 route get 1.1.1.1 2>/dev/null | sed -n 's/.* src \([0-9.]*\).*/\1/p')"
  ADDR="${ADDR:-the IP address of this server}"
  [ "$PORT" = 8788 ] || ADDR="$ADDR:$PORT"
  echo "Working. Type this server address on the screen's setup page: $ADDR"
else
  echo "Not answering yet. See why with: docker logs unraid-dash"
fi
}
main
