#!/bin/sh
# Seeder: makes test data + .torrent files into /share, seeds them with Transmission.
#   /share/payload/...            multi-file test data (random)
#   /share/multi-http.torrent     HTTP tracker
#   /share/single-udp.torrent     single file, UDP tracker
# ENC: Transmission encryption mode, 0 = allow plaintext, 1 = prefer encrypted, 2 = require
set -e
mkdir -p /share/payload/album/sub /cfg
cd /share/payload
[ -f album/a.bin ] || {
  head -c 7340033 /dev/urandom > album/a.bin        # odd sizes: pieces straddle files
  head -c 1048575 /dev/urandom > album/sub/b.bin
  echo "hello from the swarm" > album/readme.txt
  head -c 12582912 /dev/urandom > single.bin
}
cd /share
rm -f *.torrent
transmission-create -o multi-http.torrent -t http://tracker:6969/announce -s 256 payload/album >/dev/null
transmission-create -o single-udp.torrent -t udp://tracker:6969/announce -s 512 payload/single.bin >/dev/null
chmod a+r /share/*.torrent
cat > /cfg/settings.json <<J
{ "dht-enabled": false, "lpd-enabled": false, "utp-enabled": false, "pex-enabled": true,
  "encryption": ${ENC:-0}, "peer-port": 51413, "port-forwarding-enabled": false,
  "rpc-enabled": true, "rpc-whitelist-enabled": false, "rpc-authentication-required": false,
  "download-dir": "/share/payload", "message-level": 2, "speed-limit-up-enabled": false }
J
transmission-daemon -g /cfg -f &
sleep 2
transmission-remote -a /share/multi-http.torrent -w /share/payload >/dev/null
transmission-remote -a /share/single-udp.torrent -w /share/payload >/dev/null
sleep 3
transmission-remote -l
wait
