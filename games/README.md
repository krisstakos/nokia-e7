# Games

None of these contain a game. Every build or first start asks for data from a copy you own. Do not pass on packages you built from
your own ROM: some of them have the game's graphics and sound inside.

| Game | Folder | Built on | Build | You bring | Pictures per second on a real E7 |
|---|---|---|---|---|---|
| Super Mario 64 | [`sm64`](sm64/README.md) | [sm64ex](https://github.com/sm64pc/sm64ex) | `make sm64` | ROM (at build time) | 23–30 (30 is the most the game does) |
| Mario Kart 64 | [`SpaghettiKart`](SpaghettiKart/files/e7/README.md) | [SpaghettiKart](https://github.com/HarbourMasters/SpaghettiKart) | `make spaghettikart` | ROM | 25–30 in most races, about 15 in the heaviest moments |
| Ocarina of Time | [`Shipwright`](Shipwright/files/e7/README.md) | [Ship of Harkinian](https://github.com/HarbourMasters/Shipwright) | `make shipwright` | ROM | 17–20 in Kokiri Forest (20 is the original speed) |
| Paper Mario | [`PaperBoat`](PaperBoat/files/e7/README.md) | [PaperBoat](https://github.com/HarbourMasters/PaperBoat) | `make paperboat` | ROM | not measured, not confirmed on a phone |
| GoldenEye 007 | [`goldeneye-pc-port`](goldeneye-pc-port/files/e7/README.md) | [goldeneye-pc-port](https://github.com/jkdansereau/goldeneye-pc-port) | `make goldeneye` | ROM | 18–39 in Dam, 29 on average |
| Super Mario Bros. | [`smb`](smb/files/src/platform/e7/README.md) | [SMB-Vanilla](https://github.com/nukep/SMB-Vanilla) | `make smb` | `smb.nes` or `smb2j.fds` | runs, not measured |
| Crash Bandicoot | [`c1`](c1/files/doc/symbian.md) | [c1](https://github.com/wurlyfox/c1) | `make c1` | level streams from the disc | runs, not measured |
| Crash Bandicoot 2 | [`c2c`](c2c/files/e7/README.md) | [c2c](https://github.com/ughman/c2c), [PCSX ReARMed](https://github.com/notaz/pcsx_rearmed) | `make c2c` | PAL disc image | about 24 (25 is the most the game does) |
| Half-Life | [`halflife`](halflife/e7/README.md) | [Xash3D FWGS](https://github.com/FWGS/xash3d-fwgs), [hlsdk-portable](https://github.com/FWGS/hlsdk-portable) | `make halflife` | `valve/` folder | 45–51 in calm areas, 18–30 in busy ones |
| Quake II | [`quake2`](quake2/files/README.E7.md) | [Quake II](https://github.com/idsoftware/quake2) | `make q2` | `baseq2/pak0.pak` | runs, not measured |
| Quake III Arena | [`Quake-III-Arena`](Quake-III-Arena/files/README.E7.md) | [Quake III Arena](https://github.com/id-Software/Quake-III-Arena) | `make q3` | `baseq3/pak0.pk3` | runs, not measured |
| Need For Speed II SE | [`NFSIISE`](NFSIISE/files/README.E7.md) | [NFSIISE](https://github.com/zaps166/NFSIISE) | `make nfs2se` | `gamedata/`, `fedata/` | 14–20 in a race |
| Tomb Raider | [`OpenLara`](OpenLara/files/src/platform/e7/README.md) | [OpenLara](https://github.com/XProger/OpenLara) | `make openlara` | level files | runs, not measured |
| Disney's Tarzan (N64) | [`tarzan`](tarzan/README.md) | the cartridge's own program, recompiled to C with the symbols of [tarzan-n64-decomp](https://github.com/RetroReversing/tarzan-n64-decomp) | `make tarzan` | ROM (at build time and on the phone) | 29 in the first level, 24 with edge smoothing (1.0.0) |
| Bounce Boing Voyage | [`bounce`](bounce/README.md) | the N-Gage program itself, made relocatable | `make bounce` | the game's exe, library and data | 55–60 |
| Bounce Endless | [`bounce-endless`](bounce-endless/README.md) | the same, with an endless level | `make bounce-endless` | the same | 49–55 |

### About the frame rates

They come from logs written by the games on one Nokia E7 in December 2026, mostly one session per game.
Your scenes will differ. *Runs, not measured* means that the game was played on the phone but nobody wrote down a number. Emulator
frame rates say nothing about the phone, so there are none here.

- **Super Mario 64:** from a short log. The drawing code was rewritten later; that version has not been measured.
- **Mario Kart 64:** with edge smoothing on. Four players at once: about 17.
- **Ocarina of Time:** Link's house about 17, menus about 22, Hyrule Field 12.5 in an early version and not measured since.
- **Half-Life:** with the GPU renderer. The software renderer does 11–25.
- **Need For Speed II SE:** at 640x360, the phone's own resolution.
- **Bounce:** drops to about 29 for a moment while a level loads. **Bounce Endless** got more track pieces after its measurement.

`sm64` needs the image from `make sm64-image`. Quake II, Quake III, OpenLara and Crash Bandicoot need only `make image`. The others need
`make cxx-image`.

## How a port is stored

Take Quake II:

```
games/quake2/port.toml         which submodule, which patch, under which licence
games/quake2/upstream.patch    our edits to the original files
games/quake2/files/            files we added: the Qt front end, sound, input, icon, README
sources/quake2/                the submodule, pinned to the commit we worked from
```

`make q2` checks out the submodule, applies the patch, copies `files/` over it and builds. Some ports have an `upstream.delta` in place of
the patch. It holds line numbers and our own lines, without a word of the original; [LICENSING.md](../LICENSING.md) explains why.

## Working on a port

Edit in `sources/<name>`, build, then write your edits back:

```sh
make fetch APP=quake2      # check out and patch (once)
make q2
make save APP=quake2       # sources/quake2 -> games/quake2
```

`tools/port.py fetch quake2 -f` starts afresh and **throws away** unsaved edits in the checkout.

To add a port: `git submodule add <url> sources/<name>`, write a `games/<name>/port.toml` like the others, work in the checkout, then `make save`.
