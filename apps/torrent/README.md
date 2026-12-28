# E7 Torrent

A BitTorrent client for the Nokia E7, and other Symbian^3/Anna/Belle phones with Qt 4.7.4 and Qt Quick 1.1.

It runs entirely on the phone, with no PC bridge. HTTPS (trackers and `.torrent` URLs) goes through **mbedTLS 3.6 built into the app**, so it speaks **TLS 1.3**, with 1.2 as a fallback. It checks certificates against a bundled Mozilla CA store, regardless of the phone's own SSL stack, which stops at TLS 1.0 and has expired roots.

## Features

**Adding torrents**
- Magnet links (hex or base32 btih, `dn`, `tr`, `x.pe`)
- `.torrent` files
- `http(s)://…/x.torrent` URLs
- Bare info-hashes
- The clipboard
- `.torrent` files handed over by the browser (MIME type `application/x-bittorrent`)

**Protocol** (BitTorrent v1, BEP 3)
- Multi-file torrents and BEP 47 pad files, so v1/v2 hybrid torrents work. v2-only torrents are not supported.
- BEP 9/10: metadata from peers, which is how magnets get their file list
- BEP 11: peer exchange
- BEP 5: DHT
- BEP 15: UDP trackers
- HTTP and HTTPS trackers with compact peer lists

**Connectivity**
- Protocol encryption (MSE/PE, the RC4 "encryption" of uTorrent, qBittorrent, Transmission and libtorrent), both directions. **Prefer** (default) tries encrypted first and falls back to plaintext once per peer if it's refused. **Require** only talks to encrypted peers. **Off** is plaintext only.
- UPnP port mapping: on Wi-Fi, the router is asked to forward the listening port (TCP for peers, UDP for DHT). The status, including the external IP, shows under Settings. Mappings are leased for an hour, renewed every 30 minutes, and removed on exit.

**Downloading**
- Rarest-first piece order, or sequential order to watch or listen while downloading
- Endgame mode
- Choking with an optimistic unchoke
- Per-file selection
- Download and upload limits
- A queue of active downloads
- Stop seeding at a ratio

**Data safety**
- Fast resume
- Incremental hash checks that keep the UI responsive
- A peer that sends data failing the hash check is banned

**Storage on the phone**
- The default download folder is `E:/Torrents` (mass memory).
- Files over 4 GB are refused up front, because FAT32 can't store them.

## Layout

| Path | What |
|---|---|
| `src/core/` | Engine, Qt Core/Network only: `bencode`, `metainfo`, `httpclient` (HTTP/HTTPS over mbedTLS), `tracker`, `storage`, `peerconnection` (+ MSE handshake), `mse` (DH/RC4), `upnp`, `torrent`, `dht`, `session` |
| `src/ui/` | QML glue: `TorrentModel` (list), `TorrentApp` (actions, details, settings, network session), `Files` (folder browser) |
| `qml/` | UI: torrent list, add sheet, details (Info / Files / Trackers / Peers), settings, file/folder picker |
| `e7/` | mbedTLS config for Symbian and the entropy source (`TRandom`) |
| `third_party/mbedtls` | mbedTLS (Apache-2.0) |
| `certs/cacert.pem` | Mozilla CA bundle (curl.se extract), compiled into the app |
| `core.pri` | Engine + mbedTLS, shared by the app and the test tool |
| `tests/torrentcli.*` | Headless engine driver for the desktop |
| `tests/swarm/` | Test swarm: Transmission seeder/leecher, a tiny HTTP+UDP tracker, a fake UPnP router (`fake_igd.py`) |

## Build

```sh
make torrent        # mbedTLS for ARM (torrent-lib), then out/torrent.sis
make sim APP=torrent  # Qt Simulator
make torrent-cli    # desktop test tool -> build-sim/torrentcli/torrentcli
```

- **UID3:** `0xE1A57090`
- **Capabilities:** `NetworkServices` (self-signed is enough)
- **Heap:** up to 64 MB

## Testing the engine

`torrentcli` runs the same engine without a UI:

```sh
B=build-sim/torrentcli/torrentcli
docker run --rm -e HOME=/tmp -v $PWD:/work nokia-sim /work/$B --fetch https://www.cloudflare.com   # TLS check
docker run --rm -e HOME=/tmp -v $PWD:/work nokia-sim /work/$B --seconds 60 --stop-after-bytes 30000000 \
    https://releases.ubuntu.com/noble/ubuntu-24.04.5-live-server-amd64.iso.torrent
```

Options: `--out DIR`, `--data DIR`, `--no-dht`, `--limit-kib N`, `--seed N`, `--sequential`, `--insecure`, `--seconds N`, `--stop-after-bytes N`, `--encryption off|prefer|require`, `--no-upnp`.

Local swarm (`tests/swarm`):

```sh
docker build -t torrent-swarm apps/torrent/tests/swarm
docker network create torrenttest
docker run -d --name tt-tracker --network torrenttest --network-alias tracker torrent-swarm python3 /tracker.py
docker run -d --name tt-seeder --network torrenttest -v /tmp/share:/share torrent-swarm /seed.sh
# then torrentcli on --network torrenttest with /tmp/share/multi-http.torrent or single-udp.torrent
```

- `ENC=2` on the seeder or leecher makes Transmission require encryption (`0` allows plaintext).
- `/leech.sh multi-http.torrent` runs Transmission as a leecher, which tests our seeding.
- `python3 /fake_igd.py` runs a UPnP router (`MODE=ok|permanent|refuse`). SSDP multicast doesn't cross a Docker bridge, so start torrentcli with `--network container:<router container>`.

Verified on the desktop build:

| Test | Result |
|---|---|
| Multi-file torrent over an HTTP tracker from Transmission 4.0 | Files byte-identical |
| Single file over a UDP tracker | Byte-identical |
| Trackerless magnet (`x.pe`), metadata from the peer | Files identical |
| Engine seeding to engine | Works, after a fast resume |
| Ubuntu over HTTPS trackers (TLS 1.2) + DHT | About 6 MB/s on a desktop |
| Hash-only magnet over DHT | Metadata in about 12 s |
| TLS 1.3 | Works |
| Expired or wrong-host certificates | Rejected |
| Download from Transmission requiring encryption (Prefer and Require) | Byte-identical; Off is refused, as it should be |
| Seeding to a Transmission leecher: plaintext, encrypted, required | Byte-identical; Require refuses a plaintext-only leecher |
| Prefer against a peer that refuses MSE | Falls back to plaintext, byte-identical |
| Ubuntu swarm with encryption required | About 2.3 MB/s from encrypted peers only |
| UPnP: normal router, permanent-leases-only router (error 725), refusing router (718), no router | Mapped and removed on exit; retried with lease 0; error shown; "No UPnP router found" |

## Notes and limits

- No uTP, no IPv6 DHT, no BitTorrent v2-only torrents.
- MSE negotiates RC4 only, as every client does in practice. MSE hides the protocol from traffic shaping; it is not strong cryptography.
- No NAT-PMP/PCP: Qt 4 can't tell us the gateway address. Mobile networks never offer UPnP, so incoming connections there stay unlikely.
- On cellular data, Symbian asks which access point to use. Wi-Fi is preferred when one is in range.
- Incoming connections only work where the network lets them in: Wi-Fi with UPnP or manual port forwarding, rarely on mobile data. Outgoing connections are enough to download.
- Random-order downloading grows files to full size early. On FAT32 a multi-GB file takes a moment to allocate. Sequential mode avoids that.
