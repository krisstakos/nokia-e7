# Ship of Harkinian on the Nokia E7

Ship of Harkinian (the Ocarina of Time PC port, libultraship) built for
Symbian^3 / Anna / Belle. It uses the same GLES2 renderer, Qt 4.7 frontend and
QAudioOutput audio as the SpaghettiKart and PaperBoat E7 ports, with touch and
QWERTY input and HDMI TV out.

## Build

```
make cxx-image          # once: the nokia-cxx toolchain image
make shipwright         # soh.o2r, game + libultraship -> build/shipwright-e7, then out/Shipwright.sis
```

* `make shipwright-o2r` builds the asset tools for the PC (x86, in the
  `nokia-skprof` image) and packs `soh.o2r`. That archive holds only the port's
  own assets and shaders from the repository.
* `make shipwright-lib` builds the merged static library
  `libshipwright_e7.a`.
* `make sis APP=Shipwright` links that library with `e7/qt/main.cpp` through
  `Shipwright.pro`.

The package installs `Shipwright.exe` and `soh.o2r`. It contains no game data.

## Game data (from your own ROM, made on a PC)

The phone can't run the asset extractor (Torch). Make `oot.o2r` on a PC from an
Ocarina of Time ROM you own, either:

* with the desktop Ship of Harkinian, which offers to extract on its first
  start; or
* with this repository's tools:

  ```
  docker run --rm -v $PWD:/work nokia-skprof sh /work/sources/Shipwright/e7/host-tools.sh /work/path/to/roms
  ```

  The archives land in `build/soh-tools/soh/`. A Master Quest ROM gives
  `oot-mq.o2r`.

The archive must come from the same Ship of Harkinian version as the app
(9.3.1).

Copy `oot.o2r` (and/or `oot-mq.o2r`) to `E:\data\Shipwright\` on mass memory
(`F:` or `C:` also work). On start the game copies its own `soh.o2r` there. If
neither ROM archive is there, a screen says where to put it. Saves,
`shipofharkinian.json` and `e7.ini` (frontend settings) are written to the
same folder.

## Controls

**Keyboard.** Every action can take two keys, and you can rebind them in the
menu.

| N64 | Default keys |
|---|---|
| A (action) | K / Space |
| B (sword) | J / Ctrl |
| Z (target) | L / Shift |
| R (shield) / L | E / Q |
| Start | Enter / P |
| Stick | WASD or the arrow keys |
| C-up / C-down | I / N, M |
| C-left / C-right | U / O |
| D-pad | T G F H |

* The Menu key or Esc opens the settings menu, which pauses the game.
* **Button prompts follow your keys.** While you play with the keyboard, the
  button icons in the game's text ("Press A to ...", ocarina lessons, C-button
  hints) and the file screen's "A-Decide / B-Cancel" show the key bound to
  that action (e.g. "K-Decide / J-Cancel"). Touching the screen switches them
  back to the N64 buttons. With the touch buttons Off or Hidden, the keys are
  always shown.
* Sliding the keyboard open shows the bindings.

**Touch.**

* The floating stick appears where your thumb lands on one half of the screen.
* The other half has the buttons: A, B, the four C buttons as a diamond, Z, R
  and Start.
* The gear button at the top left opens the menu.

**Frontend scancodes.** The frontend sends each action as the scancode of
libultraship's default N64 keyboard mapping. Leave that mapping at its defaults
in the ImGui input editor: A X, B C, Z Z, R R, L E, Start Space, C buttons on
the arrows, stick WASD, D-pad TGFH.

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
| Anti-aliasing | Off / Fast (edge, default) / 1.5x supersampling |
| Textures | N64 3-point / smooth / pixelated |
| Frame rate | 20 (the game's own) / 30 / 60 (interpolated) |
| Vibration, strength | The game's Rumble Pak on the phone's motor, or on a DualShock 3/4 when one is connected |
| Brightness | Auto (the light sensor) / Low / Mid / High, only while the game is in front |
| Perf meter | On / off |

The phone's volume keys change the game's volume (kept in `shipwright-volume.ini`
in the app's private folder). The gear button is always there, faint when the
other touch buttons are hidden.

**Naming a file.** Start moves the cursor to END; Start or A there confirms.

**Boot.** The port's own logo is skipped; the N64 logo stays (any of A / B /
Start skips it faster). Another boot sequence chosen in `shipofharkinian.json`
is still honoured.

Ocarina of Time runs its logic at 20 fps. 30 and 60 draw extra, interpolated
frames, which costs CPU and GPU time on every one of them.

## HDMI

The E7 mirrors its screen to the TV by itself. The accessory server tells the
frontend when the cable goes in or out (event driven, as in the sm64 port, so
the frame loop makes no accessory-server calls). While the cable is in, the
screen does not time out, and the touch buttons hide by default (see **On TV**
in the menu). This works well with a Bluetooth keyboard, or with the slide
keyboard as a controller.

## Shared with the other E7 ports

The frontend is PaperBoat's (which grew out of the sm64 and SpaghettiKart
ones): the same floating stick, N64-coloured movable and mirrorable touch
buttons, opacity and size, two keys per action with rebinding, the keyboard
bindings panel when the slide opens, Auto touch mode (buttons hide while the
QWERTY is in use, come back on the next touch), the in-GL menu (Menu / Esc /
the gear button; it pauses the game), FXAA / supersampling, the perf meter and
`perf.log`, `e7.ini`, and the JSON config backup (`shipofharkinian.json.bak`)
in case the app is killed mid-write.

## Performance

Measured with the qemu ARM1136 profile (`e7/prof`, see below), CPU time per
frame at 680 MHz (low..high cost model; the game's budget is 50 ms = 20 fps):

| Where | Median | p95 |
|---|---|---|
| Link's house | 12..21 ms | 22 ms |
| Kokiri Forest | 20..34 ms | 38 ms |
| Hyrule Field (title demo) | 27..45 ms | 58 ms |
| Hyrule Field (opening cutscene, rain) | 38..63 ms | 82 ms |

The time goes to the Fast3D renderer (about 40%), building the display lists
(25%) and audio synthesis (20%). The GPU side (SGX530) isn't modelled; about 700
triangles per frame is light for it.

**Profile.** `docker run --rm -v $PWD:/work nokia-skprof sh /work/sources/Shipwright/e7/prof/run.sh 2000 demo`
(or `play`: Start/A into file 1 and walk), then
`python3 sources/Shipwright/e7/prof/analyze.py build/swprof/run-demo --by-scene`.
It reads `oot.o2r` from the emulator's `E:\data\Shipwright`.

**Taken over from SpaghettiKart** (measured on the phone there, not yet here):
client-side vertex arrays instead of one refilled VBO, cached uniforms, a GL state
shadow that answers `glGet*` (`e7_glshadow.c`), 480 cached textures at most, no
kernel mutex behind atomics and `shared_ptr` (`e7_atomics.c`), a monotonic clock
from the kernel's fast counter, the VFP's RunFast mode, a 1 MB engine stack, and
archives whose directory is read once.

**Switches.** Empty files in `E:\data\Shipwright\`, for tests on the phone:

| File | Effect |
|---|---|
| `vbo.on` | the old vertex buffer path |
| `aacopy.on` | "Fast" anti-aliasing copies the window (as up to 4.7.22) instead of drawing into a texture |
| `aatest.on` | times the anti-aliasing steps once (removed after), result in the startup log |
| `noglcache.on` | GL state queries go to the driver |
| `ieee.on` | full IEEE floats instead of RunFast (try it if physics look wrong) |
| `fxaa9.on` | the heavier 9-tap FXAA |
| `audiohi.on` | the audio thread keeps its normal priority |
| `nopad.on` | no Bluetooth controller listener |
| `trace.on` | startup log lines written one by one (to find a hang), with the steps of the first frames; by default they are kept in memory and written in batches, since each file append costs ~20 ms |
| `nocull.on` | draw scenery that is off screen too (by default the game's G_CULLDL checks are honoured) |
| `glbench.on` | measure the GL driver's cost per call at startup |
| `noskip.on` | no frame skip (by default a 20 Hz tick that is a whole tick behind real time runs without being drawn, at most one tick in four, not while paused or in a scene transition) |
| `sample.on` | profiling run (causes stutters): sampling profiler (~5 s bursts every ~20 s in a save file, each sample tagged with its scene, into `samples.bin`, plus `modules.txt`, the DLL address ranges; read with `e7/prof/samples.py samples.bin out/<build>.sym`, `E7_SCENE=85` picks one scene), GPU timing and CPU use per thread in `perf.log` |
| `nolog.on` | no `perf.log`. By default it is always written, by a low-priority thread every 30 s and on leaving the app: averages per 30 pictures, and a `late at` line for each picture that came late, with where the time went |
| `bench.on` | CPU micro-benchmarks at launch |

`shaders.lst` in the data folder lists the graphics programs the game has needed so far;
they are made while a scene loads (compiling one takes 50-70 ms). It is safe to delete.

The startup trace is in `E:\data\GameStartup\Shipwright.txt`.

## Port notes

* **Renderer.** Uses `USE_GLES2` in libultraship's OpenGL backend (see the
  PaperBoat and SpaghettiKart notes): GLSL 100, 16-bit depth, no MSAA.
* **Threads.** The game logic and the renderer share the Qt main thread
  (`soh_main`, renamed from `main` by the E7 build). Audio synthesis runs on its
  own thread. `Shipwright.pro` wraps `pthread_create` (256 KB stacks) and the
  `pthread_cond_*` calls (`e7/qt/e7_condvar.cpp`), as in PaperBoat.
* **No `thread_local`.** Symbian has no thread pointer: libultraship's
  `ResourceManager.cpp` is built with `thread_local=`, and stb with
  `STBI_NO_THREAD_LOCALS`.
* **No extraction.** The extractor and Torch are not built for the phone.
  `OTRGlobals::RunExtract` returns at once under `TARGET_E7`; the frontend
  checks for the archives before the game starts.
* **Networking.** Crowd Control, Sail and Anchor are built against a stub
  `SDL_net` (`e7/stubs`) that never connects.
* **Custom music.** Vorbis works (the toolchain's libvorbis). Opus has a stub
  `opusfile.h`, so Opus tracks play as silence.
* **Files.** libsymcxx's fstreams create files but don't write them:
  libultraship's `Config::Save` uses stdio on the phone (as in PaperBoat).
* **Heaps.** Open C has no `memalign`/`malloc.h`: `src/buffers/heaps.c`
  aligns the audio and system heaps by hand.
* **Logging.** The game logs info lines by the thousand, each a flushed write
  to mass memory. On the phone only warnings and errors go to
  `logs/Ship of Harkinian.log`, with no stdout sink.
* **Resources.** A blocking resource load runs on the caller's thread (single
  core) instead of a round trip through the loader pool, as in PaperBoat.
  The thread pool header's `thread_local`s are plain globals (no TLS on
  Symbian).
* **Floats.** Built with `-fno-fast-math -ffp-contract=off`, as upstream; the
  game's physics and RNG depend on exact float results.
