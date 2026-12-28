# Apps

Build any of them with `make sis APP=<folder>`; the package lands in `out/`. Apps marked *fetch* use a submodule,
which the build checks out by itself.

| | App | What it does | Folder | |
|---|---|---|---|---|
| <img src="e7ssh/screenshot.png" width="130" alt=""> | **E7 SSH** | SSH client: split panes, keys, xterm colours, an extra key row for the slide-out keyboard | `e7ssh` | |
| <img src="s60-maps/screenshot.png" width="200" alt=""> | **S60Maps** | Maps, search, turn-by-turn navigation and public transport; our E7 version of [artem78/s60-maps](https://github.com/artem78/s60-maps) | `s60-maps` | fetch, `make s60maps` |
| <img src="stops/screenshot.png" width="130" alt=""> | **[Stops](stops/README.md)** | Public transport stops nearby with live departures (Sofia, Bulgaria) | `stops` | fetch, needs a [timetable](#data-you-make-yourself) |
| <img src="moonlight/screenshot.png" width="200" alt=""> | **[Moonlight](moonlight/README.md)** | Streams games from a PC running Sunshine, with hardware video decoding | `moonlight` | fetch, `make moonlight` |
| <img src="torrent/screenshot.png" width="130" alt=""> | **[E7 Torrent](torrent/README.md)** | BitTorrent client | `torrent` | fetch, `make torrent` |
| <img src="localsend/screenshot.png" width="130" alt=""> | **LocalSend** | Sends and receives files with [LocalSend](https://localsend.org) on other devices | `localsend` | |
| <img src="radio/screenshot.png" width="130" alt=""> | **Omni Radio** | FM radio, internet radio, music player and FM transmitter | `radio` | fetch |
| <img src="docs/screenshot.png" width="130" alt=""> | **Docs** | Reads PDF; reads and edits word-processing documents and spreadsheets | `docs` | |
| <img src="jot/screenshot.png" width="130" alt=""> | **Notes** | Notes with a home-screen widget | `jot` | |
| <img src="weather/screenshot.png" width="130" alt=""> | **Weather** | Forecast from Open-Meteo, with a home-screen widget | `weather` | |
| <img src="stocks/screenshot.png" width="130" alt=""> | **Stocks** | Quotes and charts, with a home-screen widget | `stocks` | fetch |
| <img src="qrscan/screenshot.png" width="200" alt=""> | **QR Scanner** | Reads QR codes with the E7's fixed-focus camera | `qrscan` | fetch |
| <img src="compass/screenshot.png" width="130" alt=""> | **Compass** | Compass and spirit level | `compass` | |
| <img src="torch/screenshot.png" width="130" alt=""> | **Torch** | Camera light with an on/off widget | `torch` | |
|  | **Landscape Brightness** | Holds the brightness when a hand covers the light sensor in landscape | `landscapebrightness` | |

The pictures come from the EKA2L1 emulator with made-up data. It has no camera, FM transmitter or compass, so the QR scanner shows a
bundled test picture and the radio was built without its transmitter part. Map data © [OpenStreetMap contributors](https://www.openstreetmap.org/copyright).
Landscape Brightness has no picture: it is a plain window with two buttons that works in the background.

## Capabilities

A self-signed package may ask only for `NetworkServices`, `LocalServices`, `Location`, `ReadUserData`, `WriteUserData` and
`UserEnvironment`. S60Maps, Omni Radio and Landscape Brightness ask for more, so they need a firmware with an open installer
(Delight, Reborn) or your own signing certificate in `keys/` (see [docker/](../docker/README.md#signing)).

## Data you make yourself

- **Stops** needs `apps/stops/data/bulgaria.trn`. Make it with
  `make fetch APP=s60-maps && cd sources/s60-maps/tools/transit && python3 extract_transit.py bulgaria`. The script also takes the GTFS
  feed of any other city.
- **S60Maps** takes your own map service keys from `keys/s60-maps-keys.h`, a copy of upstream's `inc/ApiKeys.h`.
