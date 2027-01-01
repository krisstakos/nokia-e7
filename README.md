# Nokia E7 workshop

Apps, game ports and firmware tools for the **Nokia E7** (and other Symbian^3, Anna and Belle phones),
with the Docker toolchain that builds them on a modern Linux PC.

You will find our own code here and, for games built on other people's work, the *recipe*: a git submodule
pointing at the original project plus our changes. There are no games, ROMs, firmware images or ready-made
packages in this repository. Where something is needed from a game or a phone, you bring your own copy.

## What do you want to do?

| I want to… | Go to |
|---|---|
| build an app for the phone | [Quick start](#quick-start), then [apps/](apps/README.md) |
| play a game on the E7 | [games/](games/README.md) |
| change the phone's firmware | [firmware/](firmware/README.md) |
| use a DualShock 3 with a commercial Symbian game | [game-mods/](game-mods/README.md) |
| write my own app or port | [dev/](dev/README.md), [common/](common/README.md), [what the hardware really does](docs/hardware-notes.md) |
| test without a phone | [docker/](docker/README.md#testing-on-the-pc) |
| know what I may do with all this | [LICENSING.md](LICENSING.md) |

## Quick start

You need Linux, Docker, `make`, `git`, Python 3.11 or newer, and about 15 GB of disk space.

```sh
git clone https://github.com/krisstakos/nokia-e7.git      # without --recursive: ports fetch what they need
cd nokia-e7
make vendor            # Nokia's SDKs from archive.org, 3.4 GB, checked by md5
make image             # the toolchain image; builds GCC, so give it a while
make sis APP=hello     # -> out/hello.sis
```

Copy the `.sis` to the phone and open it in the file manager. First allow self-signed apps under
Settings → Applications → Installation settings. `make` on its own lists every command.

## What is in here

```
apps/          15 apps: SSH, maps, radio, torrents, documents, notes, weather, …
games/         16 games: ports as recipes, plus two builds of Bounce from your own copy
game-mods/     gamepad support for commercial Symbian games
firmware/      web editor for .fpsx firmware, command line tools, restyled lock screen, research notes
common/        modules shared by the apps and games: gamepads, brightness, widgets, vibration, …
dev/           hello world, hardware probes and test apps
docker/        the toolchain, Simulator and emulator images, and patches for EKA2L1
server/        HTTPS tile proxy for the maps app
docs/          measured facts about the E7
tools/         port.py (submodules + our changes), check.py (keeps secrets and game data out)
sources/       other people's programs, as submodules (empty until fetched)
third_party/   other people's libraries, as submodules (empty until fetched)
```

### Apps

SSH, S60Maps, Stops, Moonlight, Torrent, LocalSend, Radio, Docs, Notes, Weather, Stocks, QR scanner,
Compass, Torch, Landscape Brightness. Details and a picture of each in [apps/](apps/README.md).

<p><img src="apps/e7ssh/screenshot.png" width="150" alt="E7 SSH"> <img src="apps/weather/screenshot.png" width="150" alt="Weather"> <img src="apps/radio/screenshot.png" width="150" alt="Omni Radio"> <img src="apps/docs/screenshot.png" width="150" alt="Docs"> <img src="apps/jot/screenshot.png" width="150" alt="Notes"></p>

### Games

Super Mario 64, Mario Kart 64, Ocarina of Time, Paper Mario, GoldenEye 007, Super Mario Bros., Crash Bandicoot 1 and 2,
Half-Life, Quake II, Quake III Arena, Need For Speed II SE, Tomb Raider, Disney's Tarzan, Bounce Boing Voyage and an
endless Bounce. Each needs your own copy of the game. Details and measured frame rates in [games/](games/README.md).

### Firmware

An editor in your browser that unpacks a firmware zip, changes files, apps, languages and settings, and packs a
flashable zip again. **Flashing can leave a phone unable to start.** Keep the original firmware at hand.
Details in [firmware/](firmware/README.md).

## Licence

Our own code is [MIT](LICENSE). Some folders are under GPL or another licence instead, for example `firmware/` (GPL-3.0-or-later)
and the ports that follow the original project's licence.
[LICENSING.md](LICENSING.md) lists every folder, every third party, and why some ports are stored as line-by-line deltas.

This is a hobby project with no connection to Nokia, Nintendo, Sony, Disney, Activision, id Software, Valve, Electronic Arts or
any other company named here. Product names and logos belong to their owners and only say what works with what.
