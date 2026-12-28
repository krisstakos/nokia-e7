#!/bin/sh
# Leecher: Transmission downloads /share/<torrent> into /tmp/dl (tests our seeding).
#   ENC: 0 = allow plaintext, 2 = require encryption
set -e
mkdir -p /cfg /tmp/dl
cat > /cfg/settings.json <<J
{ "dht-enabled": false, "lpd-enabled": false, "utp-enabled": false, "pex-enabled": false,
  "encryption": ${ENC:-0}, "peer-port": 51414, "port-forwarding-enabled": false,
  "rpc-enabled": true, "rpc-whitelist-enabled": false, "rpc-authentication-required": false,
  "download-dir": "/tmp/dl", "message-level": ${LOGLEVEL:-2} }
J
transmission-daemon -g /cfg -f &
sleep 2
transmission-remote -a "/share/$1" >/dev/null
wait
