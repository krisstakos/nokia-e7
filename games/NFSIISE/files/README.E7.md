# Need For Speed II SE for the Nokia E7

zaps166's NFSIISE (the PC game of 1997 behind a Glide→OpenGL wrapper) on Symbian^3 / Anna / Belle.
The game itself is the C++ translation in the `src/Cpp` submodule (NFSIISE-CPP), so it runs
natively on the phone's ARM CPU; no emulation.

## Build (from the nokia-e7 workspace)

    git -C sources/NFSIISE submodule update --init src/Cpp
    make nfs2se          # -> out/NFSIISE.sis   (needs the nokia-qt and nokia-cxx images)

`make nfs2se-lib` builds `build/nfs2se-e7/libnfs2se.a` (game, wrapper C files, `e7/sdl_e7.c`);
the Qt frontend links it.

## Game data (not included)

Copy to `E:\nfs2se` (also searched: `F:\nfs2se`, `E:\data\nfs2se`, `C:\data\nfs2se`):

* your own `gamedata\` and `fedata\` folders from the installed game (the Special Edition),
* the loose files of `sources/NFSIISE/Need For Speed II SE/`: `install.win`, `text.eng`, `text.fre`, ...

`nfs2se.conf` is created there on the first start (all the wrapper's settings, see
`nfs2se.conf.template`). Saves, config and stats go to the same folder. Errors are appended to
the app's private folder (`fatal.txt`, `frontend.log`).

## Controls

On-screen icon buttons: gas and brake pedals, steering arrows (while tilt is off), gear up/down
chevrons (A/Z), handbrake lamp (Space), camera (C), pause/back (Esc), check mark (Enter).
In the menus only back, OK, the tilt switch and the screen-shape switch are shown, and a finger
anywhere else is the mouse: tap a menu item to pick it (the cursor moves there first, so the game
highlights the item before the click). In a race OK sits at the bottom of the right column (for the
pause menu, where GAS/BRAKE move up/down).

**Widescreen** (the 4:3 / 16:9 switch in the menus, on by default, remembered): races fill the
16:9 screen with a wider view (hor+: the game's projection, set in `_sub_433910`, is narrowed by
optimize.py's "wide" pass + OpenGL2.c `e7_wide_wrap`, and the framebuffer takes the screen's
shape, so nothing is stretched except the 2D HUD). Menus and movies stay 4:3.
On other platforms: `WideScreen=1` in nfs2se.conf.
The QWERTY and the soft keys work too (soft keys = Esc). Rebind in the game's controls menu.
The phone's volume keys adjust the game's sound in 10% steps. NFS remembers the level.
The foreground display uses fixed brightness to prevent a covered light sensor from dimming it.
Press **Ctrl+B** to cycle Auto, Low (30%), Mid (60%), and High (100%). The default is Mid and the
game remembers your choice.

With a controller connected, use the left stick to steer. Only the on-screen Menu button
is shown. Hold Menu or press **Select** on the pad to open the Motion and Sticks settings.
Press **Ctrl+G** on the phone keyboard to open the same settings. In the Motion tab, enable
**Tilt to steer** to steer by tilting the controller. Moving the left stick takes over from tilt.

Tap **Exit** or press **Ctrl+Q** to close the game. If NFS stops responding to the quit request,
the phone closes the NFS process after three seconds.
If a draw call, texture upload, or buffer swap stalls while NFS is in the foreground, the game
closes automatically after about two seconds.

### Tilt steering (option)

The **TILT** button cycles `OFF → KEYS → PAD`:

* **KEYS**: steering by tilting sends Left/Right key presses. Works with the game's keyboard setup,
  nothing to configure.
* **PAD**: the phone is a joystick ("E7 Tilt", one axis = the wheel, 8 buttons = the touch buttons).
  Choose it in the game's controls menu (Joystick 1) and assign the steering axis by tilting, buttons
  by pressing the on-screen ones. Analog steering. Crash rumble = the phone's vibra motor.

Hold the phone in landscape like a steering wheel (screen upright). The neutral position is taken when
tilt is switched on and with the **CENTER** button (shown while tilt is on); turn the wheel
~30° for full lock. The setting is remembered (`nfs2se_e7.ini`).

### Vibration

Hits shake the phone, with any controls (touch, tilt KEYS or PAD). The game's own force-feedback
effects are used: it normally turns them on only for a joystick, optimize.py's "ff" pass turns
them on always and passes every jolt to `e7_ff_jolt` (`e7/sdl_e7.c`), which drives the vibra:
a scrape along a wall is a light tick, a slow hit a short weak buzz, a fast hit a strong longer
one (strength and length follow the impact speed), a big crash a long one. The phone's
vibration profile setting is respected. The host build prints the jolts with `NFS_FF_LOG=1`.

### HDMI (TV out)

Symbian mirrors the phone's screen to the TV by itself; the app can't draw a separate TV
picture (the TV-out configuration API is not public). With the cable in (detected through the
Accessory Monitoring API, `e7/qt/e7_hdmi.cpp`), the game:

* draws the touch buttons faint (they are still there for your fingers, but barely show on the TV),
* turns tilt steering on (KEYS mode, centred at that moment) if it was off: hold the phone like a
  wheel and watch the TV. Unplugging switches it off again; changing TILT yourself keeps your choice.

Settings in `nfs2se_e7.ini` (the app's private folder): `hdmi_alpha=0.15` (button opacity on the
TV), `hdmi_tilt=0` (leave tilt alone), `hdmi_force=1` (act as if the cable is in, for testing).
If the API is refused, `frontend.log` says `hdmi: accessory monitor unavailable (<error>)` and
the screen is still mirrored, just without the HDMI mode. Tested in EKA2L1 with `hdmi_force`
only (the emulator has no HDMI); not yet with a real cable.

## How it works

    e7/sdl_e7.c       --wrap replacements for the SDL2 calls the wrapper uses and the phone's static
                      SDL lacks: window/GL (owned by Qt), message boxes, sound (the game's mixer callback
                      runs on its own thread into a ring), the tilt joystick; keys and fingers come in as SDL events
    e7/qt/main.cpp    Qt frontend: GLES2 QGLWidget (made current from the game thread), touch buttons
                      drawn over each frame, accelerometer, QAudioOutput, vibra
    e7/qt/e7_hdmi.cpp HDMI cable detection (accmonitor.dll), polled once a second by main.cpp
    e7/shim/          Open C gaps: termios, netinet/tcp.h, byteswap.h, a force-included prefix
    e7/e7_threads.c   pthread_create with 512 KB stacks; qt/e7_condvar.cpp: Open C's timed cond waits are broken
    e7/Makefile.symbian, NFSIISE.pro

## Speed

On the E7, widescreen races render at the display's native resolution by default.
Press **Ctrl+F** to toggle fast mode, which scales the race from 240 pixels high by default.
Menus and videos use their normal resolution. A fixed render size set in `nfs2se.conf`
takes precedence. You can set `fast_render_height` from 160 to 240 in `nfs2se_e7.ini`.
The E7 frontend requests VSync off to avoid waiting for a refresh during presentation.
Set `vsync=1` in `nfs2se_e7.ini` and restart the game to restore VSync.
`E:\data\GameStartup\NFSIISE-fps.txt` records FPS, internal size, draw calls, texture
uploads, and average overlay and buffer swap times.
The E7 renderer can batch consecutive primitives using up to eight textures and
reuses texture units that already hold the requested texture. The FPS log reports
`texture_slots=8` or the supported fallback, `texture_slots=4` or `texture_slots=1`.
`E:\data\GameStartup\NFSIISE-profile.txt` samples the elapsed time in triangle setup,
GLES draws, texture binding and uploads using the phone's fast counter. Each row gives
the mean per call and the sample count for that interval. Graphics calls can spend
time waiting for earlier work, so use these timings alongside the FPS log.

The E7 has one 680 MHz ARM11 core without a hardware divider and a Broadcom BCM2727 (VideoCore III) GPU whose driver
charges a lot per draw call. Measured on the host reference build (below), per race frame:

    e7/opt/optimize.py  rewrites the translation (src/Cpp/NFS2SE.cpp stays untouched) into
                        build/nfs2se-e7/NFS2SE_e7.cpp. Passes: "idle" (the race loop yields the core
                        while it waits for the 60 Hz tick, instead of spinning), "flags" (the emulated
                        x86 flags become function locals with inline helpers, after a data-flow
                        analysis in e7/opt/cfg.py shows where they cross calls; about -30% game CPU),
                        "fpu" (e7/opt/fpu.py: the x87 stack depth is fixed per point in a function, so
                        stack slots become local doubles held in VFP registers; 130 functions),
                        "regs" (e7/opt/regs.py: eax..edi become function locals, stored/reloaded only
                        around calls that use them; push/pop/movs/mul/div become free inline helpers;
                        another ~30% game CPU). Both need -fwrapv (x86 wraps on signed overflow).
                        PASSES=idle make nfs2se limits the passes.
    Glide2x renderer    (GLIDE_BATCHING, src/Glide2x/OpenGL2.c) the textures live in one 2048x1024
                        atlas (the shader clamps to each slot, so it matches CLAMP_TO_EDGE exactly),
                        blend modes are done in the shader, lines are batched and redundant state calls
                        are dropped: about 1800 draw calls per frame become about 25.
                        grFogTable keeps the expanded tables (the game alternates two every frame)
                        and expands without dividing. putVertex reads the per-draw state once per
                        triangle instead of per vertex.

e7/host/ builds the same code for i386 Linux (Docker image nfs2-host32, e7/host/Dockerfile) and
benchmarks it headless: bench.sh drives the menus into a race and reports game-thread CPU per frame
(GALLIUM_NOOP=1 takes the GPU out). Host numbers, game thread per frame: 4.3 ms before, ~1.0 ms now.

### E7 profile (e7/prof/)

    docker run --rm -v $PWD:/work nokia-skprof sh /work/sources/NFSIISE/e7/prof/run.sh 400 33.333 fps30
    docker run --rm -v $PWD:/work nokia-skprof sh /work/sources/NFSIISE/e7/prof/run.sh 400 16.667 fps60
    python3 sources/NFSIISE/e7/prof/analyze.py build/nfs2prof

These commands build the game side with the phone's compiler flags (ARMv6, VFP, the optimize.py
translation) as a headless static binary (prof_host.cpp: e7_host.h without a window, counting GL
functions, a virtual clock, scripted menus into a single race with gas held and weaving). It runs
under qemu-arm -cpu arm1136 with an instruction and L1-cache counting plugin (e7insn.c, all threads
summed). The ARM1136 cycle model is at 680 MHz, and the GPU model is a BCM2727 fill-rate range.
Results for a race frame (default track, 640x360 widescreen):

    CPU   5.2 M instructions, ~37 k I-misses + ~49 k load misses (store misses don't allocate)
          13.7 .. 26.1 ms (low .. high cost model), + GL driver 0.6 .. 1.9 ms + overlay
          (first profile: 5.7 M instructions, 17.3 .. 30.3 ms)
          The cost doesn't grow with game ticks per frame: it is all per rendered frame.
    GPU   25 draws, 3.1 k triangles, 0.81 Mpixels (incl. the 640x360 blit): 3.3 .. 6.8 ms
    =>    CPU-bound at ~15 .. 29 ms per frame: 30 fps (vsync) with headroom; 60 only in light scenes.
    hot   grDrawTriangle 8%, _sub_480330 (projection) 5%, _sub_4326E0 4%, _sub_497B24 4%

What brought it down: one interleaved 40-byte vertex stream in the renderer (instead of five
arrays), 32-bit fast paths for the x86 div/idiv (no 64-bit libgcc division), optimize.py "chp"
(drops 125 calls of ___CHP, a no-op here), atlasSetCurrent skipping the texture already current,
and optimize.py "hand" (e7/opt/hand.py): _sub_480330, the vertex transform + projection, written
in C. E7_CHECK_HAND=1 at optimize time builds both versions and compares every output (131 k calls
in a host race: bit-identical). -Os for the translation was tried: slower (more I-misses).

Cache misses are about half of the CPU time in the high estimate. The model counts store misses as
line fills, but the ARM1136 doesn't allocate on writes, so the truth is likely nearer the low end.

qemu checks alignment where EKA2L1 doesn't. That found GCC merging the game's unaligned int32
stores into STM, which is a fatal alignment fault on a real ARM11. The optimize.py pass "align"
accesses to32i/to16i/to64i (and movs/stos) through aligned(1) types, so they stay single LDR/STR.

## Status

Runs in EKA2L1 through the menus and into a race (touch menus, GAS/steering work); far too slowly
there to judge speed (the emulator translates ARM code and the GL calls). Not tested on a phone yet.
If it is slow, set `FixedRenderingSize=1` and `WindowSize=400x300` in `nfs2se.conf` to render smaller.
Debugging: `E7_TRACE=1` (make variable and environment) builds a trace: every translated function
logs its index into a ring that a watchdog writes to `E:\nfs2se\e7trace.txt` each second (index ->
name: build/nfs2se-e7/NFS2SE_e7.cpp.names).
The tilt direction/strength and the button layout are untested on hardware.
