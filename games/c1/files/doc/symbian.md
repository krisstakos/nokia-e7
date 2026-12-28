# Building and testing for Symbian (Nokia E7)

How to build an app against the Symbian^3 SDK and test it, using the `nokia-e7`
workspace this checkout lives in (`../../` from the repo root). The full
reference is `../../README.md`; this is the short working version.

**Status of c1 itself:** builds and runs on the emulated E7 (title, menus, first
level render and respond to input). See [c1 on the E7](#c1-on-the-e7).
Everything else below works today for the other apps in `apps/`.

All commands run from the workspace root:

```sh
cd nokia-e7
```

## Toolchain

Everything runs in Docker; nothing Symbian is installed on the host.

| Image        | Built by          | Contents                                                        |
|--------------|-------------------|-----------------------------------------------------------------|
| `nokia-qt`   | `make image`      | Symbian^3 SDK 1.0, Qt 4.7.4 + Mobility 1.2.1, GCC 14.2 `arm-none-symbianelf`, GnuPoc (`elf2e32`, `makesis`, `signsis`) |
| `nokia-sim`  | `make sim-image`  | Qt Simulator (x86 desktop build of the same app)                |
| `eka2l1`     | `make eka-image`  | EKA2L1 emulator: runs the real ARM `.sis` on real E7 firmware   |
| `nokia-sm64` | `make sm64-image` | `nokia-qt` + Python 3.11, for ports that need asset tools       |

`make vendor` (SDK
downloads, 3.4 GB) and `make image` are needed once.

## Building

```sh
make sis APP=<name>          # apps/<name>/<name>.pro -> out/<name>.sis
```

- Runs `docker/scripts/build-app.sh` inside `nokia-qt`: `qmake`, `make`,
  `make sis`. Shadow build in `build/<name>/`, package copied to `out/<name>.sis`.
- Incremental: a no-change rebuild of `hello` takes about a second.
  For a clean build, `rm -rf build/<name>` first.
- Signed with Qt's self-signed certificate, or with `keys/selfsigned.{cer,key}`
  if they exist.
- `make shell` opens bash in the toolchain container (`qmake`, `make`,
  `arm-none-symbianelf-gcc` on `PATH`, workspace mounted at `/work`).

### Several builds in a row

Each build is a foreground `docker run --rm`, so a queue is just a shell loop:

```sh
for a in hello sensors jot; do make sis APP=$a || break; done
```

Different apps use separate `build/<name>` directories, so they can also run
in parallel (`make sis APP=a & make sis APP=b & wait`). Do not run two builds of
the **same** app at once: they share one build directory.

To leave a long build running and keep the log:

```sh
nohup make sis APP=<name> > build/<name>.log 2>&1 &
```

### Ports of C games (the pattern c1 would follow)

`games/sm64` is the model: the game is cross-compiled to a static library by
its own makefile, then a small Qt frontend (`.pro`) links it and gets packaged.

```sh
make sm64-lib      # game's Makefile with TARGET_SYMBIAN=1 -> libsm64.a
make sm64          # sm64-lib, then `make sis APP=sm64 IMAGE=nokia-sm64`
```

See `games/sm64/README.md` and `games/sm64/sm64.pro` for heap size, linker
addresses for large embedded data, VFP flags and GLES2 libraries.

## Testing

Three levels, cheapest first. Only the last one is proof.

### 1. Qt Simulator (x86, fast, Qt/QML apps only)

```sh
make sim APP=<name>
```

Builds for desktop in `build-sim/<name>` and opens the phone skin on your X
display. Pick **Nokia N8** in the Control window (640x360, same as the E7).
It cannot catch ARM crashes, memory limits or capability problems, and it is
of no use for a native game port.

### 2. EKA2L1 (the real `.sis` on E7 firmware)

The E7 (`RM-626`) is already installed in `.eka/`. On a fresh machine:
`make eka-device FW=<folder with the .vpl>`.

```sh
make eka-run SIS=out/<name>.sis EKA_DEVICE=RM-626   # installs the .sis, starts container `eka`
docker/scripts/eka-api.sh GET  /status              # "started":true, running session
docker/scripts/eka-api.sh GET  /apps                # find the app's UID
docker/scripts/eka-api.sh POST /apps/0x<UID3>/launch
make eka-shot                                       # screenshot -> out/eka.png
docker/scripts/eka-api.sh POST /input/touch '{"x":180,"y":320}'
docker/scripts/eka-api.sh POST /input/key   '{"key":"backspace"}'   # names: GET /keys
docker/scripts/eka-api.sh POST /input/text  '{"text":"HELLO"}'      # letters, digits, spaces
make eka-stop
```

- **`make eka-run` first removes any running `eka` container.** Only one runs
  at a time; check `docker ps` before starting if another session may be using it.
- Headless by default (private Xvfb). `EKA_SHOW=1` on `eka-run`, or
  `make eka-gui`, puts the emulator window on your display.
- Log: `.eka/EKA2L1.log`. Panics and missing imports show up there.
- App data: `.eka/data/drives/c/` (settings under `Data/.config/<app>/` or
  `Private/<UID3>/`).
- Fake GPS: `docker/scripts/fake-gps.sh LAT LON`.

Typical edit-test loop:

```sh
make sis APP=<name> && make eka-run SIS=out/<name>.sis EKA_DEVICE=RM-626 \
  && sleep 20 && docker/scripts/eka-api.sh POST /apps/0x<UID3>/launch \
  && sleep 5 && make eka-shot
```

Adjust the sleeps: the firmware takes a while to boot, and `GET /status` shows
when it is up.

### 3. The phone

1. Once: **Settings > Applications > Installation > Installation settings >
   Software installation: All**.
2. Copy `out/<name>.sis` over USB mass storage or Bluetooth and open it in the
   file manager.

Self-signed packages may only use `NetworkServices`, `LocalServices`,
`Location`, `ReadUserData`, `WriteUserData`, `UserEnvironment`. Anything more
needs CFW (Delight) or your own signing.

## c1 on the E7

```sh
make c1            # c1-lib (libc1.a via sources/c1/Makefile.symbian) + out/c1.sis
```

- **Game data:** extract `S0/S*.NSD|NSF` from your own disc image, lowercase the
  names, and put them in `sources/c1/streams/` (git-ignored). On the phone/emulator
  they go in `E:\c1\streams` or `C:\data\c1\streams`.
- **Layout:** `src/e7/` is the platform layer (GLES2 renderer, touch/keys,
  22 kHz SFX mixer, silent music stub); `qt/main.cpp` is the Qt frontend;
  `c1.pro` packages it. Game code in `src/` is shared with the PC build.
- **Build gotchas:** engine headers are found with `-iquote src` (their
  `math.h` redefines `sin`/`cos`/`sqrt`; with `-I` the SDK's `math.h` wins and
  every rotation matrix silently becomes zero). `fdim` is renamed in `common.h`.
- **Log:** `<private dir>/c1.log` (emulator: `.eka/data/drives/e/private/E1A57013/`)
  has level id, fps and primitive count every 60 frames.
- **Controls (same frontend as c2c, `qt/main.cpp`):** touch = floating D-pad stick on
  the left half, Cross (jump) / Square (spin) / Circle / Triangle / Start / Select on
  the right, ☰ top left opens the options menu (also Esc, Menu key, or OPTIONS in the
  title menu). Keys: arrows/WASD, Space/K Cross, Ctrl/J Square, Shift/L Circle,
  I/Tab Triangle, Enter/P Start, Backspace/O Select; all rebindable in *Key bindings*.
  Sliding the keyboard open shows the bindings.
- **Options menu:** touch controls Off/Auto/Always, opacity, size, *Move touch
  buttons* (drag; Esc or ☰ = done), On TV (HDMI: hide/show buttons), key bindings,
  screen 4:3/wide/wider, 30/60 fps, 4x MSAA and 16/32-bit colour (restart), dithering,
  vibration + strength, sound, show FPS, quit. The menu pauses the game (it runs inside
  a buffer swap over a copy of the last frame, and holds the game clock).
  Settings: `c1.ini` in the private folder (old `c1keys.cfg` graphics/vibration values
  are imported once).

### Still to do

- **Music:** implemented in `src/e7/e7_midi.c` (sequencer + sampler on the game's
  own bank and sequences); checked headless, not yet listened to.
- **Texture memory:** `src/pc/gfx/tex.c` preallocates ~28 MB of GPU and RAM
  textures; make it lazy / 16-bit before judging the real phone.
- **Speed on hardware:** emulator numbers (30 fps) say nothing about the
  680 MHz ARM11; profile on a real E7.
- **Saves/password screen, pause menu, exit:** untested.
