# Disney's Tarzan (Nintendo 64) for the Nokia E7

The cartridge's own program, turned into C and compiled for the phone's processor. The public decompilation is not complete, so nothing is
built from its source files; its list of names and addresses tells the recompiler where the functions are.

| | |
|---|---|
| `tools/recomp.py` | MIPS machine code to C, one function at a time. About 50 library functions are left out and replaced by ours |
| `rt/os.c`, `rt/pad.c` | the N64's system calls: threads, messages, timers, overlays, controllers, Controller Pak |
| `rt/gfx.c`, `rt/gl.c` | F3DEX2 display lists drawn with OpenGL ES 2: one vertex and one index buffer per picture |
| `rt/musyx.c` | the sound mixer (GPL-2.0-or-later, see [LICENSING](../../LICENSING.md)) |
| `rt/view.c` | the game's visibility test, widened for 16:9 |
| `qt/main.cpp` | the phone side: touch, keys, gamepad, menu, sound output |
| `host/`, `prof/` | automatic checks on the PC and a cost estimate for the phone |

## Build

You need your own ROM (USA, 16 MB, big-endian `.z64` for this step) and a checkout of
[tarzan-n64-decomp](https://github.com/RetroReversing/tarzan-n64-decomp) for its `build.json`.

    make cxx-image                                                          # once
    make tarzan-gen TARZAN_ROM=tarzan.z64 TARZAN_SYMS=…/build.json          # once
    make tarzan                                                             # out/tarzan.sis

`build/tarzan/gen` and the `.sis` contain the game's program. Keep them to yourself, like the ROM.

## On the phone

Put the ROM in `E:\data\Tarzan\` (or `F:`, `C:`). Saves (`tarzan.sav`), settings (`tarzan.ini`) and `perf.log` appear next to it.

After every finished level the game's progress is saved by itself as `TARZAN AUTO`; choose it under Load Game. If it would replace the progress of
another game, that one is kept as `TARZAN OLD`. What happens inside a level is not saved.

Measured on an E7 with 1.0.0: 28.6 fps in the first level, 24.3 with edge smoothing, where the game waited 15 ms per picture for the GPU. Since 1.0.1
backgrounds and counters share one texture and equal draws are merged (about 55 instead of 145 per picture), a smoothed picture is shown while the game
already works on the next one, and the sound has a thread of its own. 1.0.1 is not measured on the phone yet.

| Action | Touch | Keys (can be changed) | Gamepad |
|---|---|---|---|
| move | left half of the screen | arrows, WASD | left stick, D-pad |
| jump | A | Space, K | Cross |
| high throw | B | J, Ctrl | Square |
| low throw | C down | M | L2 |
| stab | C right | L | Circle |
| swipe | C up | I | Triangle |
| pound | Z | H, Shift | R2 |
| fruit | L, R | Q, E | L1, R1 |
| pause | START | Enter, P | Options |
| port's menu | top left | Esc, menu key | |

An empty file called `profile` in the ROM's folder starts the sampling profiler; it writes `samples.bin` (see `games/SpaghettiKart/files/e7/prof/samples.py`).
