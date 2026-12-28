# PaperBoat on the Nokia E7

The PaperBoat PC port (libultraship) built for Symbian^3 / Anna / Belle.
It uses the same GLES2 renderer, Qt 4.7 frontend and QAudioOutput audio as the
SpaghettiKart E7 port, with touch and QWERTY input and HDMI TV out.

## Build

```
make cxx-image          # once: the nokia-cxx toolchain image
make paperboat          # game + libultraship -> build/paperboat-e7, then out/PaperBoat.sis
```

`make paperboat-lib` only builds the merged static library
`libpaperboat_e7.a`. The step after that is `make sis APP=PaperBoat`, which
links it with `e7/qt/main.cpp` through `PaperBoat.pro`.

The package installs `PaperBoat.exe` and `paperboat.o2r`, which holds the
port's own shaders and fonts built from `port/`. It contains no game data.

## Game data (from your own ROM, made on a PC)

The phone can't run the asset extractor (Torch). You make `pm64.o2r` on a PC
from a Paper Mario (USA) ROM you own, SHA-1
`3837f44cda784b466c9a2d99df70d77c322b97a0`. Run the desktop PaperBoat once
and select the ROM; it writes `pm64.o2r` next to itself.

Copy `pm64.o2r` to `E:\data\PaperBoat\` on mass memory (`F:` or `C:` also
work). On start the game copies its own `paperboat.o2r` there. If `pm64.o2r`
is missing, a screen says where to put it. Saves, `paperboat.cfg.json` and
`e7.ini` (frontend settings) are written to the same folder.

## Controls

**Keyboard.** Every action can take two keys, and you can rebind them in the
menu.

| N64 | Default keys |
|---|---|
| A | K / Space |
| B | J / Ctrl |
| Z | L / Shift |
| R / L | E / Q |
| Start | Enter / P |
| Stick | WASD or the arrow keys |
| C-up / C-down | I / N, M |
| C-left / C-right | U / O |
| D-pad | T G F H |

* The Menu key or Esc opens the settings menu, which pauses the game.
* **Button prompts follow your keys.** While you play with the keyboard, the
  button icons in the game's text ("Press A to ..."), the action command
  buttons in battle, the battle tips and the pause menu tutorial show the key
  bound to that action (e.g. "K" for A). Stick prompts in action commands get
  the key's name under the stick. Touching the screen switches them back to
  the N64 buttons. With the touch buttons Off or Hidden, the keys are always
  shown.
* A tap shorter than a frame still reaches the game, and the keypad Enter
  works as Enter (Start).
* Sliding the keyboard open shows the bindings.

**Touch.**

* The floating stick appears where your thumb lands on one half of the screen.
* The other half has N64-coloured buttons: A, B, Z, C-down, C-left, C-right
  and Start.
* The gear button at the top left opens the menu.

**Frontend scancodes.** The frontend sends each action as the scancode of
PaperBoat's own default keyboard mapping. Leave that mapping at its defaults in
the ImGui input editor:

| N64 | Default scancode |
|---|---|
| A | X |
| B | C |
| Z | Z |
| R | R |
| L | E |
| Start | Space |
| C buttons | Arrows |
| Stick | WASD |
| D-pad | TGFH |

## Menu

| Option | Choices |
|---|---|
| Touch buttons | Off / Auto / Always / Hidden. Auto hides them while the keyboard is open. |
| Touch opacity, size | |
| Move touch buttons | Drag the buttons to new positions |
| Layout | Stick left / buttons right, or mirrored |
| On TV | Hide buttons or show buttons while HDMI is connected |
| Key bindings | Rebind keys; a separate entry shows the keyboard controls |
| Resolution | 640x360 (native) / 480x270 / 320x180 |
| Anti-aliasing | Off / FXAA (default) / 1.5x supersampling |
| Textures | N64 3-point / smooth / pixelated |
| Frame rate | 30 / 60 (interpolated) |
| Perf meter | On / off |

On a slow scene, use 480x270 with FXAA before you drop the frame rate.

## HDMI

The E7 mirrors its screen to the TV by itself. The frontend checks for the
cable every 4 s. While the cable is in, the screen does not time out, and
the touch buttons hide by default (see **On TV** in the menu). This works well
with a Bluetooth keyboard, or with the slide keyboard as a controller.

## Profiling

`prof/` builds the game for ARMv6 Linux and runs it headless under
`qemu-arm -cpu arm1136`. A TCG plugin counts instructions and simulates the
caches, and the scripts turn the counts into ARM11 (680 MHz) frame times. GL
calls are stubbed and counted, and can optionally feed a GPU fill-rate model.
No ROM data is packaged: the run reads `pm64.o2r` from the emulator's data drive.

    docker run --rm -e PBPROF_TAG=play -v $PWD:/work nokia-skprof \
        sh /work/sources/PaperBoat/e7/prof/run.sh 600 play   # or: 1300 demo (reaches a battle)
    python3 sources/PaperBoat/e7/prof/analyze.py build/pbprof/run-play [--by-map]
    python3 sources/PaperBoat/e7/prof/hot.py build/pbprof/run-play [--callers]

Options (environment): `PBPROF_GPU=1` (GPU model, `gpu.py`), `PBPROF_LOCKS=1`
(who takes mutexes), `PBPROF_COPYSTACKS=1` (who hashes strings, and CVar
reads per call site; `stacks.py`, `home/cvars.csv`), `PBPROF_SKIPBUILD=1`.

The headless VI ticker gives one game step per presented frame, so wall-clock
waits (sleeps, timeouts) run far more often per frame than on the phone. Read
the "main" section with that in mind.

## Port notes

* **Renderer.** Uses `USE_GLES2` in libultraship's OpenGL backend:
  * GLSL 100 shaders and a 16-bit depth buffer.
  * No MSAA, sRGB or stencil; decals use depth bias only.
  * Mip level 0 only (the game's mipmaps are disabled). LOD uses
    `GL_OES_standard_derivatives` when the driver has it, and level 0
    otherwise.
  * Lights are capped at 7 so the uniforms fit the VideoCore's
    uniform limit.
* **Threads and `thread_local`.** Symbian has no `thread_local`. The interrupt
  mask in `src/port/os/Int.cpp` tracks the owner thread and a depth instead.
  stb and the audio scratch buffer are plain globals.
* **libultra.** libultraship's `os`, `os_vi`, `os_mesg`, `os_vm` and
  `os_time` duplicate PaperBoat's `src/port/os`, so they are left out.
* **No extraction.** The extractor, Companion/Torch and the native file dialog
  are not built. Without `pm64.o2r` the engine exits instead of offering to
  extract.
* **elf2e32.** It can't put a DLL import address into data, so
  `effect_utils.c` wraps `sqrtf` in a local function for its effect table.
* **Fonts.** One 13 px monospace ImGui font is used for all fonts, which saves
  heap.
* **Array uniforms.** A driver may report an array uniform with fewer elements
  than declared when the shader only reads the first ones (`texture_width[2]` in
  a one-texture shader). Some GLES2 implementations, EKA2L1 among them, then
  reject a larger `glUniform*v` count. The backend uploads at most the reported
  size; otherwise text, HUD and backgrounds (textured rectangles) disappear.
* **Threads.** Open C gives `std::thread` an ~8 KB stack. `PaperBoat.pro`
  wraps `pthread_create` to ask for 256 KB. Open C's condition variables
  corrupt their wait queue when a timed wait races a signal, which killed the
  VI ticker and froze the game. Every `pthread_cond_*` call is wrapped and
  goes to `e7/qt/e7_condvar.cpp` (Symbian semaphores).
* **Files.** libsymcxx's fstreams create files but don't write them. The config
  and the save files use stdio (`SaveManager_WriteText`/`ReadText`), and an
  empty or damaged save reads as an empty slot.
* **Heaps.** The game's heap arrays are 16-byte aligned. The heap code
  assumes this, and the phone's linker only gives them 4 bytes.
* **Speed.** Fast3D reuses the draw state for back-to-back triangles
  (`mTriCache` in libultraship's interpreter), which halved its CPU time. The
  audio envelope mixer skips per-sample ramping when the volume is steady, and
  it and `aMix` use ARMv6 SIMD (`HAS_ARMV6` in `src/port/audio/mixer.c`, bit-exact
  with the C path; `-DMIXER_NO_ARMV6` turns it off).
  The render loop waits on the game's next gfx task (`OS_SpWaitPendingTask`)
  instead of sleeping 1 ms and polling. Symbian rounds that sleep up to its
  system tick, and every poll re-ran event handling and CVar lookups by name.
