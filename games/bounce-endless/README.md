# Bounce Endless for the Nokia E7

The original N-Gage 2.0 program, running natively: its ARM code is not translated but made relocatable, and our own code takes the
place of the N-Gage services (`src/platform.c`) and adds the wide screen, the analog stick and the gamepad (`src/hooks.c`).
This version adds an endless run and an island on the world map, and installs next to the normal one.

Nothing of the game is in this folder. From your own copy you need:

| File | Where |
|---|---|
| `Bounce3D.exe` (uncompressed) and `nrenderer-uncompressed.dll` | `original/` (unpack them with `firmware/tools/e32decomp.py`) |
| `worldmap_plain.hgr`, the plain world map | `original/` |
| the game's data files | `data/` |

The two `.tsv` files list which system functions the program calls; `tools/convert.py` reads them.

The headers `src/worlds.h`, `src/letters.h` and `src/endless_track.h` are made from your data by `tools/endless.py`. Run it before the first build.
Build with `make bounce-endless` (needs `make cxx-image`).

What the game's internal fields mean was worked out by
[Bounce-Boing-Touch-Voyage](https://github.com/Murad101012/Bounce-Boing-Touch-Voyage). No code was taken from it.
