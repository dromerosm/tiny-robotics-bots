#!/bin/sh
# Send the lab CA, the server certificate and its key to the board, over the
# home network, with the update token. The board saves them in NVS and starts
# HTTPS (443) and mutual TLS (8443) on the lab network at once.
#
#   CORES3_LITE_OTA_TOKEN=... tls/send-certs.sh <folder> [host]
#   tls/send-certs.sh --delete [host]       # remove them all, HTTPS off
#
# <folder> is the one tls/make-certs.sh made. The key goes over plain HTTP
# on the home network once; the token protects the endpoint.
set -eu
: "${CORES3_LITE_OTA_TOKEN:?set CORES3_LITE_OTA_TOKEN}"
if [ "${1:-}" = "--delete" ]; then
  HOST="${2:-cores3-lite.local}"
  curl -fsS -m 20 -X POST -H "X-Token: $CORES3_LITE_OTA_TOKEN" "http://$HOST/tls?part=all&delete=1"
  exit 0
fi
DIR="${1:?usage: tls/send-certs.sh <folder> [host]}"
HOST="${2:-cores3-lite.local}"
for part in ca:ca.pem cert:server.pem key:server.key; do
  name="${part%%:*}"
  file="$DIR/${part#*:}"
  [ -f "$file" ] || { echo "error: $file not found" >&2; exit 1; }
  printf '%s: ' "$name"
  curl -fsS -m 20 -X POST -H "X-Token: $CORES3_LITE_OTA_TOKEN" --data-binary @"$file" \
    "http://$HOST/tls?part=$name"
  sleep 1
done
curl -fsS -m 10 "http://$HOST/tls"
