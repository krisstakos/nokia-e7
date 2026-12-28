# GoldenEye 007 on the Nokia E7

The PC port built for the Nokia E7 (Symbian^3 / Anna / Belle), in the layout
of the other E7 game ports in the nokia-e7 tree (sm64, Shipwright,
SpaghettiKart): the game + port layer as one static library, linked into a Qt
frontend that owns the full-screen GLES2 surface.

**Status: phase 1 complete in the emulator; a real-phone test is next.** In
EKA2L1 the game plays the intro, takes key input (Enter = Start) and runs the
file select, mission select and the Dam level without crashing, with touch
controls (drawn overlay) and the QWERTY keyboard, sound (QAudioOutput) and
the settings menu (the port's options overlay, which also takes taps).
Vibration and HDMI are wired up but need the phone. A profile on the ARM1136
model estimates about 23 ms CPU per Dam frame on the phone (see *Open work*). Engineering record:
finding D573 in `docs/dev/findings.md`; tracker row in `docs/ROADMAP.md` §4.

## Build (in nokia-e7)

```
make cxx-image        # once: the nokia-cxx toolchain image
make goldeneye        # libge007_e7.a (build/ge007-e7), then out/GoldenEye.sis
```

* `make goldeneye-lib` runs `e7/CMakeLists.txt` with `e7/toolchain-e7.cmake`
  (nokia-cxx, C compiled by `e7/ge-cc`). `GE_ROMID=pal-final` / `jpn-final`
  select the other regions.
* `GoldenEye.pro` (repo root) links the library with `e7/qt/main.cpp`.

The package holds no game data.

## Game data

Copy your own ROM (`ge007.ntsc-final.z64` or `baserom.u.z64`) and the
`*-ilp32` sidecar folders made from it on a PC to `E:\data\GoldenEye\`
(mass memory; `F:` or `C:` also work). The phone can't run the converters.
Make the sidecars with the PC steps of `docs/building.md` but pass
`--abi ilp32` to `tools_pc/d43_emit.py`, `d69_emit.py` and `d88_emit.py`
(they write `pcmodels-<r>-ilp32/` and `pccg-<r>-ilp32/`). Saves, `ge007.ini` and `ge007.log` are written to the same
folder.

## Controls

| | Keyboard (E7 QWERTY, ini defaults) | Touch |
|---|---|---|
| Move | W A S D, arrows (Up/Down) | left half: stick from where you touch |
| Turn / look | Left / Right | drag on the right half |
| Fire | Space | Fire (red crosshair) |
| Aim | Shift | Aim (ring) |
| A: next weapon / OK | Q | A (blue) |
| B: use / back | E | B (green) |
| Start | Enter / Select | pause button, top right |
| Reload / crouch | R / Ctrl | circular arrow / down arrow |
| Settings menu | Backspace | menu button, top left |

The touch buttons look like the other E7 ports' (round, N64 colours) and
can be changed in the menu, page Touch & Mouse: Touch buttons (Off / Auto,
which hides them on a key press / Always), opacity, size, Touch layout (stick
left or right), Move touch buttons (drag them; the menu button = done) and
Reset touch layout. They are `E7.Touch.*` in `ge007.ini`.

In the settings menu: tap a row (or drag a slider), or use the arrows and
Enter; Backspace goes back, Backspace at the top or the menu button closes
it.

Vibration: the phone's vibra motor is player 1's Rumble Pak; its strength is
the menu's Controller > Vibration slider (`Input.RumbleScale`, 0 = off).

Gamepads and multiplayer: pads come in through `e7/e7_pad.h` (for the
Bluetooth pad driver: `e7_pad_attach`, `e7_pad_button`, `e7_pad_axis`,
`e7_pad_rumble`); the port then treats them exactly like PC gamepads. A
second controller unlocks Multiplayer (2-4 player split screen). With one pad
the touch/keyboard player is P1 and the pad P2; with two or more the pads are
P1..PN (`Input.MPMode` in the menu changes this). To try it without pads, put
a file `e7testpads` holding a number (1-4) in the data folder: that many idle
pads are attached at start.

HDMI: the E7 mirrors the screen to the TV by itself; while the cable is in
the screen doesn't time out. The touch buttons hide on the first key press
(a Bluetooth keyboard or the slide keyboard) and come back on a touch. With a
gamepad connected only the menu button stays, half transparent, and still
takes taps.

The keys are `[Input.Bind]` entries in `ge007.ini` (or the menu's Key
Bindings); each touch button presses whatever its action is bound to.

## Layout

```
e7/CMakeLists.txt     game + port layer -> libge007_e7.a (PC CMakeLists.txt untouched)
e7/toolchain-e7.cmake nokia-cxx toolchain, C through ge-cc
e7/ge-cc              C driver without nokia-cxx's C++ prefix header
e7/shim/errno.h       no `errno` macro in C (os.h has struct fields named errno)
e7/e7_mem.cpp         fixed-address memory (cart base + arena in one reserved
                      chunk) and the map of the process's own memory
e7/e7_glproc.c        GLES 2.0 entry points by name, for glad
e7/gfx_e7.cpp         fast3d window backend (replaces gfx_sdl2.cpp)
e7/e7_frontend.h      C ABI between the game side and the Qt frontend
e7/e7_threads.c       --wrap=pthread_create: 256 KB minimum stacks
e7/e7_stubs.c         no update check on the phone
e7/e7_input.cpp       Qt key events -> SDL keyboard state (input.c polls it);
                      touch controls, their layout and settings (E7.Touch.*)
e7/e7_audio.c         SDL queued-audio calls (--wrap) -> the Qt audio sink
e7/e7_pad.c, .h       gamepads from an external driver: SDL game controller
                      calls (--wrap) -> the attached pads
e7/e7_layout_check.c  compile-time struct size/offset pins for the ILP32 data
e7/qt/main.cpp        Qt frontend: GLES2 surface, main-thread frame loop,
                      touch button drawing (QPainter textures), HDMI watch, vibra tick (../../common/e7vibra in nokia-e7)
e7/qt/e7_condvar.cpp  pthread_cond_* wrapper (from the Shipwright E7 port)
e7/prof/              ARM1136 profile: run.sh, analyze.py, prof_host.cpp,
                      armel-toolchain.cmake (see *Profile*)
GoldenEye.pro         the Qt app
```

## How it runs

* The game's N64 threads are pthreads (`port/src/libultra.c`), as on the PC.
  Each finished display list is queued for the Qt main thread, which owns the
  GLES2 context and renders it (`portRenderWorkerPoll`, the D481 render worker
  without a thread). The game keeps its own pacing.
* Memory: Symbian can't map at fixed addresses, and `0x80000000` is ROM space
  on the phone. One disconnected chunk reserves a window and pages are
  committed where the absolute symbols point: the ROM at the E7 cart base
  0x30000000, the 8 MB arena at 0x20000000 (one view,
  `PORT_DRAM_K0_BASE == PORT_DRAM_V1_BASE`). `src/game` is unchanged.

To hear it in EKA2L1, pass the host's PulseAudio into the container, e.g.
`make eka-run ... EKA_FLAGS="-v $XDG_RUNTIME_DIR/pulse/native:/tmp/pulse-native
-e PULSE_SERVER=unix:/tmp/pulse-native -v ~/.config/pulse/cookie:/root/.config/pulse/cookie:ro"`;
without it the emulator has no audio device and the game drops its audio
blocks (logged as D204 notes).

## Profile

```
docker run --rm -e HOME=/tmp -v $PWD:/work nokia-skprof \
    sh /work/sources/goldeneye-pc-port/e7/prof/run.sh 600   # Dam frames
python3 sources/goldeneye-pc-port/e7/prof/analyze.py build/geprof
```

Builds the game with the phone's code generation as a headless Linux binary
(`e7/prof/prof_host.cpp`: counting GL stubs, scripted input into Dam), runs
it under `qemu-arm -cpu arm1136` with the instruction and cache counting
plugin from `sources/c1/prof`, and prints ms per game frame per thread at
680 MHz. `GEPROF_HOT=1` (then `analyze.py ... --hot`) adds a per-function
table; `GEPROF_DETERM=1` uses the repeatable `GE_DETERM` clock, which
inflates the scheduler and input cost (see D573). Game data comes from the
emulator's `E:\data\GoldenEye` (`GEPROF_DATA` to override).

Result (Dam, 680 MHz, GPU not modelled): about 22 ms CPU per game frame
(real-time run 19-32 ms low..high before the renderer changes below): fast3d
11-19 ms, game logic 4-7, audio 3-5. Renderer changes on the E7 (D573):
colours go to the GPU as normalized bytes (`GE_PACKCOLOR`), the backface
cull has no divides, the per-triangle state is cached between state
commands (`GE_TRICACHE`) and the texture-coordinate maths runs in the vertex
shader (`GE_UVSHADER`). `GE_TRICACHE=2` and `GE_UVSHADER=2` check every
cache hit / every coordinate against the CPU path and log `TRICACHE:` /
`UVSHADER:` lines; 0 turns a change off to compare. Together they take the
per-triangle cost from about 2,470 to 1,530 instructions. `GEPROF_DETERM` runs are not repeatable frame for frame (D117), so
render changes are checked in EKA2L1 and by construction, not by hashes.
`GEPROF_PADS=n GEPROF_MP=1` profiles a split-screen match instead (Temple,
2 players: 10-21 ms; 3 players: 16-27 ms).

4.7.14 (see D573): integer vertex emission from a per-state plan
(`e7_emit_vertex`), triangle rejection on flags left by the vertex loop, a
constant-gain mixer path, `RFastLock` for the port's mutexes, no `glGet*` or
`glFlush` in a frame, leaner fragment shaders. Totals from two runs are not
comparable (the scene differs by up to 30% in triangles): divide by triangles
and audio bytes. Per triangle the render code went from 12.6-13.8 us to 10.4 us,
audio from 0.9 to 0.5-0.6 us per KB.

### On the phone: perf.log

`perf.log` in the data folder (fresh each run, written every 5 s by a
lowest-priority thread) has, per 120 frames: fps, ms for drawing / GPU wait /
touch overlay / swap / waiting for the game, a frame time histogram, what
ended the draws, audio. Empty files in the data folder switch things:

| File | Effect |
|---|---|
| `perfgl.on` | times each GL call and the GPU wait (glFinish; slows the game) |
| `oldshader.on` | the full fragment shaders of 4.7.13, to compare |
| `nolog.on` | no perf.log |
| `ieee.on` | full IEEE float mode, as until 4.7.14 (4.7.15 runs every thread in VFP RunFast) |
| `sample.on` | one diagnosis run: 25 s into a level, ~20 s of samples of where each thread runs; writes `samples.bin`. The file is removed when it starts. Adds a `phone:` line (CPU of every thread on the phone). Report: `python3 e7/prof/samples.py samples.bin out/GoldenEye-<version>.sym` |
| `speedtest.on` | with `sample.on`: first nine 60-frame stretches (`TEST` lines in perf.log: normal, glFinish before the swap, an 80x45 corner picture, no draw calls). The picture shrinks during it; removed when it starts |
| `nobatch.on` | draws are not merged (as before 4.7.17) |
| `novbo.on` | merged draws go to the driver as client arrays, not as one vertex and one index buffer |
| `waytest.on` | compares the drawing ways (buffers, arrays, direct) over the first ~540 level frames, writes `WAY` lines to perf.log and keeps the cheapest for that run |

## Open work

Done: the ROM at the E7 cart base 0x30000000, identity `OS_K0_TO_PHYSICAL`
with a runtime host-memory map for fast3d, GLES2 / GLSL ES 1.00 renderer
mode, the LE + ILP32 data flavour (models, bg/stan, setups, audio banks) and
the ABI-only game-side edits it needed, touch and keyboard controls, the
settings menu with taps, sound, vibration, HDMI, the default overscan crop,
a fast3d per-triangle hoist, packed colour attributes, a per-triangle
state cache and the UV maths in the vertex shader (all in D573).

On a real E7 (EKA2L1 can't answer these):
1. Speed and memory: EKA2L1 runs on the host GPU and CPU; BCM2727 (VideoCore III) GPU time is not
   in the profile.
2. Touch: stick dead zone and look sensitivity on the real screen.
3. Vibration and HDMI (no vibra or accessory server in the emulator).
4. The Bluetooth pad driver on `e7/e7_pad.h`, rumble on a pad, and
   multiplayer on the larger arenas.

Later, optional: vertex transform in the shaders is not worth it (about
1.5 ms, and the CPU cull, reject and near clip need the clip-space
positions). A PC golden capture (`tools_pc/verify.sh dam`, plus
`GE_PACKCOLOR=1 GE_TRICACHE=1 GE_UVSHADER=1`) for the shared fast3d code.
