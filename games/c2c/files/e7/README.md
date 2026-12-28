# Crash Bandicoot 2 (c2c) on the Nokia E7

The c2c static recompilation of *Crash Bandicoot 2: Cortex Strikes Back* (PAL),
built for Symbian^3 / Anna / Belle as a Qt app (`c2c.sis`, UID 0xE1A57034).

```
recompiled game (srczz -> e7/tools/zzsplit.py, src/)  ─┐
PCSX core (srcemu: GTE, CD-ROM, DMA, timers, HLE BIOS) ├─ libc2c.a  (e7/Makefile.symbian, nokia-cxx)
ReARMed gpulib + gpu_unai (+ ARM asm), dfsound         ─┘
e7/port: static plugin table, cycle scheduler, glue
e7/qt/main.cpp: Qt frontend (c2c.pro)
```

## What you need

Your own **PAL** disc image (SCES-00967), raw BIN/CUE (MODE2/2352 with full
sector headers) or a single BIN/ISO. No game data is in this repository or in
the package.

Copy it to the phone as `E:\c2c\` (mass memory), e.g. `E:\c2c\c2c.cue` +
`E:\c2c\c2c.bin`. The app also looks in `F:\c2c`, `C:\data\c2c`, `D:\c2c` and
its private folder; in each it takes `c2c.cue`, `c2c.bin`, `c2c.iso`,
`c2c.img`, otherwise the first `*.cue`, otherwise the first `*.bin/*.iso/*.img`.
The game's EXE is read from the disc.

The memory card is `c2c.mcd` next to the disc image (created on first start;
128 KB raw format, interchangeable with other emulators). Saves go through the
game's own save menu.

## Controls

Touch (landscape):
- left half: floating D-pad stick (8-way; the base follows the finger)
- right side: Cross, Square, Circle, Triangle, L1, R1, Start, Select;
  a finger can slide from one face button to the next
- top-left ☰: options menu

QWERTY (rebindable in *Key bindings*): arrows / WASD = D-pad, Space/K = Cross
(jump), Ctrl/J = Square (spin), Shift/L = Circle (crouch), I/Tab = Triangle,
Q/E = L1/R1, Z/C = L2/R2, Enter/P = Start, Backspace/O = Select.
Esc / the Menu key opens the options. Sliding the keyboard open shows the
bindings; with *Touch controls: Auto* the touch buttons hide while it is open.

## Options

| option | |
|---|---|
| Touch controls | Off / Auto / Always, opacity, size, *Move touch buttons* (drag; Esc or ☰ = done) |
| On TV | Hide buttons or show buttons while HDMI is connected |
| Renderer | **GPU** (GLES2 draws the PSX commands; textures are decoded once on the CPU into a cached atlas, so the shader stays simple enough for the VideoCore III), GPU 2x (1024×512 internally: sharper, mostly for a TV), Software (gpu_unai on the CPU) |
| Screen | **16:9 widescreen** (GTE hack: projected X × 3/4, full screen), 4:3 (pillarbox), Stretched |
| Smooth scaling | bilinear upscaling of the PSX frame |
| Anti-aliasing | FXAA post-process on the GPU |
| Frame skip | Off / Auto (skips rendering while behind 50 Hz) / 1 / 2 / 3 |
| Lighting, Transparency | Software renderer only: gpu_unai shading/blending (off = faster, flatter). Greyed out with the GPU renderer, which always does both |
| Sound | dfsound (44.1 kHz, reverb, interpolation) |
| Speed limit | 50 Hz PAL pacing (off = as fast as possible, sound drops) |
| Show FPS | drawn / emulated frames per second |

Settings: `c2c.ini` in the app's private folder. The log, `c2c.log`, is written next to
the disc image (e.g. `E:\c2c\c2c.log`): renderer self-test and a `perf:` line every 5 s.

## HDMI

The E7 mirrors its screen to the TV by itself (640x360 → 720p). The frontend
checks for the cable every 4 s (accessory monitor, no capabilities needed).
While the cable is in, the screen does not time out and the touch buttons hide
by default (see **On TV**). Play with a Bluetooth keyboard or the slide
keyboard. A file named `nohdmi` in the app folder disables the check.

## Build

From the nokia-e7 root:

```
make c2c          # libc2c.a (nokia-cxx) + out/c2c.sis
make c2c-lib      # only the archive -> build/c2c-e7/libc2c.a
make c2c-clean
```

Host test build (nokia-skprof, headless, PPM screenshots + WAV):

```
docker run --rm -v $PWD:/work nokia-skprof make -C /work/sources/c2c/e7/host -j8
sources/c2c/e7/host/build/c2c-host DISC FRAMES [OUTDIR] [PADSCRIPT]
#   PADSCRIPT: "frame+len:hexbuttons,...", bits as C2C_PAD_* in e7/port/c2c_port.h,
#   e.g. "400+5:8,700+5:4000" = Start at frame 400, Cross at 700
#   env: C2C_SHOT_EVERY, C2C_NOSOUND, C2C_FRAMESKIP, C2C_WIDE (1 = 16:9 GTE hack)
```

## Profiling (E7 workload estimate)

```
docker run --rm -v $PWD:/work nokia-skprof sh /work/sources/c2c/e7/prof/run.sh /work/sources/c2c/c2c.cue 1500 "400+5:8"
python3 sources/c2c/e7/prof/analyze.py build/c2cprof     # ms per frame: core / gpu / spu
python3 sources/c2c/e7/prof/hot.py build/c2cprof         # hottest functions and groups
```

The ARM build (`e7/host` `ARM=1 PROF=1`) uses the phone's code generation and
the gpu_unai/dfsound assembly and runs under `qemu-arm -cpu arm1136` with the
counting plugin from `sources/c1/prof` (instruction classes + ARM1136 L1 caches).

## Implementation notes

- **Code split**: `srczz` (one 800-function translation unit in the original)
  is split per function by `e7/tools/zzsplit.py`; cross-file gotos become tail
  calls (`ZZ_GOTO_EXT`), jump-register returns go back to the dispatcher.
- **Static build** (`C2C_STATIC`): no DLLs. MIPS registers are `psxRegs` itself,
  RAM and scratchpad accesses are inline (`c2c_ram`), only I/O goes through the
  PCSX handlers. Interrupt checks happen at a precomputed cycle target
  (`c2c_cycle_target`) instead of on every block; idle vblank waits skip to the
  next event (`c2c_idle_skip`).
- **GTE**: the game's GTE calls go straight into `srcemu/gte.c` (no COP
  dispatch); the projection is integer-only, with the widescreen squeeze.
- **Plugins**: `e7/port/c2c_plugins.c` maps the srcemu plugin API onto ReARMed
  gpulib/gpu_unai and dfsound (a `c2c` out driver), and a pad fed by the
  frontend.
- **Frontend**: the game runs in its own thread (1 MB stack). Each vblank,
  `c2c_port_vsync` paces to 50 Hz (nudged by the audio ring level), sets the
  auto-frameskip advice, and returns the pad. Frames are converted to RGBA5551
  on the game thread; the GUI thread uploads and draws them with GLES2 under
  the touch overlay and menu. Timed condvars are avoided (Open C's are broken,
  see PaperBoat).

## Status

Builds for the phone and the host. Runtime testing, the widescreen check and
profiling still need a PAL disc image; see the main README for upstream notes.
