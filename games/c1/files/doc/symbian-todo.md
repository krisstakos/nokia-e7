# c1 on the Nokia E7: what still needs doing

State as of this writing: builds with `make c1` (from the nokia-e7 workspace),
installs on the emulated E7 (EKA2L1, RM-626), and the title screen, menu, island
map and first level (N. Sanity Beach) render and respond to key taps at 30 fps
in the emulator. Everything below is unverified or unfinished.
See `doc/symbian.md` for build and test instructions.

## 0. Done since this file was first written

- 2026-11-14: touch controls, key bindings and options moved to the Qt frontend
  (`qt/main.cpp`, the c2c frontend): movable/resizable buttons, opacity,
  Off/Auto/Always, HDMI, keyboard help page, show FPS. The game-side binding screen,
  touch overlay and first-level key hint (`e7_platform.c`) are gone; notes below
  about them are history.
- Key hint box on the first level (small, built from the current bindings,
  hidden by any key press or touch, or after ~10 s).
- Key binding screen: choosing OPTIONS in the game's title menu opens it (hooked
  in `TitleUpdate`, `src/title.c`); also a touch "KEYS" button (top right) and the
  Menu key;
  3 slots per action, Enter to change, Backspace to clear, Esc to close.
  Bindings are saved to `c1keys.cfg` in the app's private folder.
- Verified in the emulator: boot, title, island map, level 1, enemies, death and
  respawn, key hint and binding screen rendering.

## 1. Must fix before it is a real game

### Music: implemented, needs listening tests
- `src/e7/e7_midi.c` plays the game's own sound bank (VAB) and sequences (SEQ)
  directly: ADPCM waves decoded once and cached per bank, an event sequencer in
  sample time, up to 18 voices at 22.05 kHz with linear interpolation, and the
  SPU-style attack/decay/sustain/release envelope from each tone's raw registers.
  Fades, volumes, pause/resume and the two-track (master + slave) case follow the
  engine's calls. A bad bank falls back to silence (the engine calls `exit(-1)`
  if `SwSepOpen` returns -1).
- Checked headless (`prof/`, audio dump to `build/c1prof/audio.raw`): both banks
  open, sequences parse (480 ticks per quarter note, ~153 bpm), 50 s of audio with
  no clipping, peak 22% / typical 3% of full scale after the engine's own
  8/24 gain on the music voice, almost no silent gaps. Music costs about 1 ms of
  CPU per frame (audio section 0.3-0.6 ms -> 1.1-2.1 ms). Ran in level 1 on the
  emulated phone at 30 fps without faults.
- Not verified by ear: nobody has listened yet (the emulator's audio output does
  not work). Listen to `out/c1-music-test.wav`, then the phone. Things to check:
  overall loudness against the sound effects, pitch (the old backend lowered tones
  by their `shift` value; only 3 percussive tones have one), vibrato/portamento
  (ignored), the loop point (the whole sequence restarts; controller loop markers
  are not used), and release tails.
- Debug: build with `-DE7_MIDI_DEBUG` (`EXTRA_CFLAGS` for `prof/run.sh`) to log
  every tone's parameters.

### Fill the whole screen (16:9) without stretching: done, tune on hardware
- `e7_gles.c` (`ComputeViewport`, `GLDrawImage`) has three view modes, chosen every
  frame: 4:3 (only if the window is not wider), zoomed 3D view, and picture view.
- 3D scenes (gameplay, island map, in-engine cutscenes): the level data only lists
  the world polygons that were visible in the original 4:3 view, so the full 16:9
  width shows ragged edges. The view shows `E7_WIDE_COLS` columns (default 276;
  256 is the original) and is zoomed uniformly to fill the screen, keeping the
  original pixel shape; a few rows at the top and bottom are cropped. Small
  flecks of background colour can still show at the far corners; lower
  `E7_WIDE_COLS` for fewer, raise it to see more. `-DE7_WIDE=0` turns it all off.
- Fixed 512x240 pictures (splash and loading cards, level complete): the whole
  picture is shown at its normal size across the full width. Only the main menu
  background is mirrored into the sides; the text-on-black cards get plain black
  sides (mirrored text looked wrong).
- Real fix for the edges would be new visibility data; not feasible from the
  existing lists.
- Open: HUD sprites stay where the 4:3 layout put them (inside the picture);
  `GLDrawImage` re-uploads the 512x240 menu picture every frame (about 0.5 MB, worth
  caching on the phone); level-complete screen not looked at in wide mode.

### Texture memory: mostly done
- Done (`src/pc/gfx/tex.c`): the cache's static data went from 67,112,012 bytes
  (64 MB) to 5,990,732 bytes (5.7 MB). The lookup table is packed (22-byte
  entries, 0x4100 slots per page instead of 72-byte entries x 0x8000), the CPU
  shadow copy of every atlas is gone (each new texture is converted in a small
  staging buffer and uploaded as a sub-rectangle), and GL atlases are created on
  first use. Also dropped `src/util/tree.c` from the Symbian build (two 2 MB
  static debug buffers).
- Measured in level 1 on the emulator: 15 atlases, 6 MB of GL texture memory
  (`atlases=` / `gpu_tex=` in `c1.log`), against about 28 MB before.
- Still open: check other levels for peak atlas count; consider RGBA4444 uploads
  if GPU memory is tight (would trade colour precision); `GLSetupPrims` still
  calloc's an 8 MB primitive buffer (log the real peak, then shrink with an
  overflow guard); a texture upload per new texture may cost frames while a level
  streams in, so profile on hardware.

### Performance on real hardware
- Estimated with `prof/` (QEMU ARM1136 model + instruction/cache counters, same
  cost model as the sm64 profiler; run `docker run --rm -v $PWD:/work
  nokia-sm64prof sh /work/sources/c1/prof/run.sh 2100`, then
  `python3 sources/c1/prof/analyze.py build/c1prof`; never run two at once, they
  share output files). CPU side only: GL driver and GPU time are stubbed.
- Level 1 (N. Sanity Beach, 1328 frames): 11.8-16.4 ms median per frame
  (p95 18.6 ms) against a 33.3 ms budget at 680 MHz; about 6 M instructions per
  frame. Title and menus are heavier: 17-24.7 ms median, p95 29.2 ms.
  Worst single frame 110 ms (a level-load frame).
- Workload in level 1: median 568 draw calls and 1130 GL state calls per frame
  for only about 1800 triangles. The GPU load is small; the risk is driver call
  overhead on the phone. Next step: cache GL state (program, uniforms, blend,
  bound texture) to cut redundant calls, then consider batching across atlases.
- Not measured: real GL driver cost, real cache behaviour (miss penalties in the
  model are guesses), memory bandwidth, and the SFX mixer under heavy load.
- Still needed: a run on an actual E7 (`c1.log` has fps and primitive counts).

### Performance pass 1 (done): GL calls, timers, surface
- `e7_gles.c`: GL state cache (program, texture, blend, uniform, viewport, scissor are
  only sent when they change), ONE shader for everything (flat-colour primitives
  sample a 1x1 white texture with half their colour; the shader doubles it), and one
  vertex buffer uploaded once per batch. Profile, level 1: GL state calls per frame
  1107 -> 586, menus 51 -> 21. Draw calls are unchanged (~561 per frame): they are
  set by texture changes in the engine's draw order. Real effect on the phone's
  driver is not measured.
- Touch overlay: circles use a precomputed table instead of `sinf`/`cosf` (about 560
  slow trig calls per frame); that section dropped from 1.9 ms to 0.3 ms.
- `c1.log` now has a timing line every 60 frames: average (max) ms per frame for
  game (everything outside GLUpdate), pace (sleep to hold 30 fps), emit (building
  vertices), submit (GL draw calls) and swap (overlay + buffer swap). Read it from
  the first real-phone run. `-DE7_NO_TIMING` removes it.
- The Qt surface asks for RGB565 (5-6-5 bits); check what the phone actually gives.

### Performance pass 2 (done): draw calls, vertices, projection, loading
- Shared textures (`src/pc/gfx/tex.c`): every atlas is placed inside one big 2048x1024
  texture (more are added if it fills; size comes from `GL_MAX_TEXTURE_SIZE`), with a
  small white patch in its last row that flat-coloured primitives sample. A texture
  change no longer ends a draw. Level 1: draw calls 561 -> 236 per frame (p95 380),
  GL state calls 586 -> 32. GPU texture memory is about the same (8 MB, one texture).
- Vertices are 12 bytes instead of 20 (`e7vert`): 16-bit integer positions (quarter
  pixels for the touch overlay), 16-bit texel positions in 1/16 texel steps scaled in
  the vertex shader. About 77 KB of vertex data per frame in level 1.
- Projection (`SwRotTransPers` in `src/pc/gfx/soft.c`): the two 64-bit software divides
  per vertex became 32-bit floor divisions with the same result. Instructions per frame
  in level 1 fell from 6.5 M to about 3.9 M; game section about 14 ms -> 8 ms.
- File loading (`NSFileReadRange` in `src/ns.c`): files are now closed (two handles were
  leaked per level load), opened in binary mode, a missing file returns an error instead
  of crashing, and a 256 KB stdio buffer is used for the multi-megabyte read. The
  profile cannot measure file I/O; the 150 ms load-frame stall that remains is CPU work
  on the pages (relocation, parsing), not I/O.
- Level load stall (measured with `prof/analyze_load.py`; build the profile with
  `LOADMARKS=1`): the title -> level 1 change went from 73 ms to 32.7 ms of CPU.
  Two causes: (1) the texture cache table was cleared with a 5.7 MB `memset` on every
  level change (25 ms); entries now carry a per-page generation number, so clearing a
  page is a counter bump (`PageClear` in `tex.c`); (2) converting 266 textures rebuilt a
  256-entry palette every time (30.6 ms); palettes are now cached (verified against a
  copy of the raw clut data, so a reused address can never give a wrong palette) and the
  copy loops are tighter (15.4 ms). What is left of the load: texture conversion 15 ms,
  the first frame's game logic and transform 14 ms, a second init pass 3 ms. File I/O
  (a ~6 MB read) cannot be measured in the profile and will depend on the card.
- The 8 MB primitive buffer is kept across levels (`GLFreePrims` at exit) instead of
  being freed and re-allocated; the profile showed this was not the cause of the stall,
  but it avoids a pointless 8 MB allocation per load.
- Wide 3D view: shows `E7_WIDE_COLS` (264) columns and the original rows 12..228, so the
  HUD is not cropped, with a horizontal warp in the vertex shader: exact original shape
  in the middle, stretch growing smoothly to about 33% at the very edge. It is applied
  per vertex, so a very large polygon that crosses the stretched zone is bent slightly
  differently from a true per-pixel warp.
- Level 1 CPU estimate now: 8.4-12.9 ms per frame (p95 15 ms) against 33 ms; menus
  2.4-3.9 ms (before this work: 12.6-18.0 and 17-24.5).
- Risks to check on the phone: the 2048x1024 texture (falls back to 1024x512 if the GPU
  reports less), vertex attribute formats (16-bit integer positions), RGB565 surface.
- Next levers: the level-load CPU stall (profile it function by function), merge draws
  further by sorting blend modes where the depth order allows, replace `msqrt`/trig
  tables with VFP where hot, lower internal resolution if the phone turns out fill-bound.

### HUD
- The fruit, lives and pickup HUD objects exist (logged), but I have not seen
  them draw. They only show when a counter changes, so collect fruit or break a
  crate and check. If missing, the same sprite path as the title logo is the
  first place to look.

### Title menu states are unfinished upstream
- `doc/issues.md`: entering any title state other than the map from the main menu
  (OPTIONS, LOAD GAME, PASSWORD) hangs or crashes, even on the PC build. On the E7
  the cause shows up as a menu object reading a register through its NULL
  `interrupter` link in `GoolOpMisc` (`src/gool.c`); a guard (`GoolLinkOk`) now
  skips such ops and logs "GOOL bad link", so the game no longer crashes, but those
  screens render blank.
- OPTIONS is redirected to the key binding screen. LOAD GAME and PASSWORD are not
  redirected yet and are still broken. Real fix: work out what sets the
  interrupter for event sends from title code, in the decompilation.
- The in-menu rows (START / LOAD GAME / PASSWORD / OPTIONS) come from the game's
  own scripts in the data files, so adding a native "KEYS" row is not possible
  without editing game data.

### Touch controls: redesigned, needs a real-phone check
- Round buttons with icons (`DrawTouchOverlay` in `src/e7/e7_platform.c`): Jump (up
  arrow) and Spin (circular arrow) stacked on the right edge with Spin above Jump,
  pause (two bars) in the top-left corner, round KEYS button (keyboard icon) top
  right, floating round stick on the left half with a faint d-pad hint at the usual
  spot. Layout is computed from the window size in `Layout()`.
- Multitouch: up to 8 touches are tracked, each with its own role, so stick, Jump and
  Spin work at the same time; a held thumb may slide from Jump to Spin or onto a
  button from empty space (`e7_touch_move`). The emulator can only inject one touch
  at a time, so two real fingers are untested.
- Check on the phone: button sizes and spacing for thumbs, whether the stack suits
  your grip, the dead zone of the stick (`h/16` px), and that a thumb resting
  on the pause button does not trigger it by accident (its touch area is twice its
  drawn radius).
- Picture cache for the title/menu screens (`title_image_gen` in `src/title.c`,
  `GLDrawImageCached`): menu CPU time fell from 17-24.5 ms to 2.7-3.5 ms per frame
  in the profile, and the 480 KB per-frame texture upload is gone.

### Key binding follow-ups
- Check on a real E7 keyboard: which Qt key codes arrive for Sym/Fn/Ctrl, whether
  the Menu key reaches the app (it may be reserved by the OS), and how many keys
  can be held at once without ghosting (jump + direction).
- Bindings are not applied to the engine's own text prompts (password screen).
- The binding screen does not pause the game underneath; open it from the title
  or map screen.

### ARM-specific correctness
- The engine reads packed PSX data structures in place. Unaligned loads may
  fault or misbehave on ARM11 depending on OS settings; nothing has crashed in
  the emulator but the emulator is not strict about this. Watch for hangs or
  glitches on hardware.
- Behavior that differs between x86 and ARM: shifts by 32 or more (x86 wraps,
  ARM gives 0), float-to-int conversion of out-of-range values (ARM saturates),
  signedness of plain `char` (the build uses `-fsigned-char` to match x86).
  Audit `src/` for these if anything looks wrong in only some places.

## 2. Untested paths

- Held input: the emulator API only taps keys, so continuous movement, running,
  jumping and spinning while moving have not been tried.
- Touch controls (floating stick, Jump, Spin, Start): written but never driven;
  check layout, dead zone, multitouch and the overlay hiding while the keyboard
  is used.
- Pause menu, level completion screen, bonus rounds, boss levels, death and
  respawn, game over.
- Password screen and load game (broken upstream, see above).
- Saving: `src/pc/card.c` replaces the PSX memory card with one file, `c1save.dat`
  in the app's private dir (atomic temp+rename, checksum, magic/version). It answers
  `CardControl` ops 2-10 synchronously and fills `card_flags_ro`,
  `card_part_count_ro` and `card_partinfos[0]` from the decompiled bit layout.
  Host round-trip tested (save, load, corrupt file, format). Verified in the emulator
  with a seeded `c1save.dat`: the title's LOAD GAME screen shows slot 1 with the saved
  levels/keys/gems, and loading it (Cross) opens the island map at the saved progress.
  NOT yet verified: writing a save from the in-game save prompt (after a level), the
  slot name/icon (`card_str`, `card_icon` are not filled), the "new device" ops (7, 8),
  and saving when the app is backgrounded.
- Exit paths: Back/Escape and closing the window set the quit flag; confirm the
  app shuts down cleanly and frees GL resources.
- Backgrounding (switch away and back): audio suspend/resume and the paused
  frame loop are untested.
- Sound effects: the mixer is wired up but nobody has confirmed audible output.
  The emulator log showed a cubeb stream init error, so audio may be unavailable
  there; verify on the phone.

## 3. Rendering gaps and polish

- Semi-transparent and wireframe primitive types: blend modes 1 and 2 are
  implemented; type 3 (debug wireframe) is skipped. Compare visually against the
  PC build for water, glass, shadows and fades.
- The game is shown at 4:3 centred in the 640x360 screen. Decide whether to
  offer a stretched/fill mode and move the touch controls onto the side bars.
- Screen brightness fades and the black bars at the top and bottom of the game
  area are reproduced; check them on a real display.
- Frame pacing sleeps between frames; check for judder and battery use.
- Anti-aliasing/filtering: textures use nearest filtering like the PC port.
  Consider an option for linear filtering.

## 4. Packaging and deployment

- Game data is not in the `.sis` (219 MB). Document or automate copying
  `streams/s*.nsd|nsf` to `E:\c1\streams` on the phone. Consider loading from the
  memory card path first and a clear error if data is missing (the missing-data
  dialog exists).
- Self-signed `.sis` only allows a limited set of capabilities; the app asks for
  none. Confirm it installs on a real E7.
- Proper app icon (`qt/c1.svg` is a placeholder), vendor info, version number.
- `TARGET.UID3` is `0xE1A57013` (free UID reserved for c1).
- Add `make c1` and the streams extraction step to the workspace README.

## 5. Code hygiene

- Debug logging in `src/e7/e7_gles.c` (`c1.log` every 60 frames) is useful; keep
  it but make it optional via a define so release builds do not write files.
- The touch overlay uses plain rectangles; draw proper buttons with labels.
- Unused PC-only code is not built for Symbian (SDL, Dear ImGui, FluidSynth,
  desktop GL); keep it that way and avoid pulling it in through new includes.
- Changes to shared game code are small: the `fdim` rename in `src/common.h`,
  the include guard in `src/math.h`, and the Symbian timer in `src/pc/time.c`.
  Re-check that the PC build still compiles before merging.
- Nothing is committed yet. New files: `Makefile.symbian`, `c1.pro`, `qt/`,
  `src/e7/`, `doc/symbian.md`, this file.

## 6. Suggested order

1. (done) Lazy, packed texture cache.
2. Run on a real E7: measure fps, memory, crashes.
3. Held-input and touch testing, then gameplay passes through several levels.
4. Saving (Symbian file-based memory card replacement).
5. (done, needs listening) Music sequencer.
6. Packaging, icon, README, release build.
