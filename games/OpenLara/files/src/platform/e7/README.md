# OpenLara for the Nokia E7 (Symbian^3 / Anna / Belle)

The classic fixed-point OpenLara engine (the one behind the GBA / 3DO / 32X ports)
built natively for the E7, rendered by the GPU (GLES2) at the native 640x360:

- game logic and animation stay fixed point on the ARM11 (30 Hz);
- `render_gl.cpp` replaces the GBA software rasterizer. The GPU draws with a depth
  buffer, perspective-correct texturing and per-pixel Gouraud shading;
- room geometry is static: every room goes into a VBO once per level and the vertex
  shader transforms, lights (incl. underwater caustics) and fogs it; the GPU culls
  back faces and the room's portal rectangle becomes a scissor. Faces with animated
  textures (water, lava) get their UVs patched in place;
- meshes (Lara, enemies, items), sprites and shadows are transformed on the CPU
  and streamed each frame;
- the 8-bit tiles are converted to one RGBA5551 atlas at level load (gamma baked
  in); lightmap shading, the underwater tint and fades are vertex colour / a
  uniform, so the fragment shader is a single texture fetch;
- at native resolution the frame is drawn straight into the window; the inventory
  background and the menu backdrop are one-off renders into textures;
- the 2D UI (text, bars, inventory) is laid out in a virtual 320x180 and scaled 2x.

Menu -> Resolution picks the 3D resolution: 640x360 (native, default), 480x270 or
320x180 (offscreen, then upscaled, optionally smooth) if the GPU ever becomes the
bottleneck.

Menu -> **Draw distance** (slider, 5..16 sectors, classic = 10, tick mark) moves the
far clip and the fog with it (`VIEW_DIST` is the runtime `gViewDist` on the E7);
further means more rooms drawn.

Menu -> **Texture filtering**: Smooth (default, bilinear) or Pixelated (the original
look). Only the 3D world is filtered; `flush_c` switches the atlas back to nearest
for the 2D UI so the font stays sharp. Atlas UVs sit on texel centres, so filtering
never bleeds into neighbouring tiles, and transparent texels take an opaque
neighbour's colour at load so cut-out edges get no dark fringe.

Menu -> **Anti-aliasing**:
- **Fast (FXAA)**, the default: works on any GPU at every resolution. The frame is
  rendered into a texture (`e7_set_offscreen`) and the frontend copies it to the
  window through a reduced FXAA shader (`FXAA_VS`/`FXAA_FS` in `e7_qt.cpp`): 9
  texture reads per pixel, 5 of them from vertex-shader coordinates. It replaces the
  plain copy the low-resolution modes already do; at native resolution it costs an
  extra full-screen pass. If the shader fails to link, the frame is shown unfiltered.
- **4x MSAA** asks for a multisampled window surface on the next launch (native
  resolution only). Without driver support the menu says "(n/a)"; a launch that
  never shows a frame with it falls back to FXAA (`video/aa_trial` in the ini).

## Build (from the nokia-e7 workspace)

    make openlara          # -> out/OpenLara.sis   (needs the nokia-qt image)

`OpenLara.pro` compiles `src/fixed/common.cpp`, `src/platform/gba/sound.cpp` and the
files here through the engine's `__GBA_WIN__` code path; `-D__E7__` removes the
Windows headers, sets the 320x180 UI space and the float projection (`fixed/common.h`).
Built with `-mfpu=vfp -mfloat-abi=softfp` (elf2e32 `--fpu=vfpv2`), like the Quake 2 port.

## Game data (not included)

Copy the packed level data to `E:\openlara\data\` (also searched: `F:`, `C:\data\openlara`,
`D:`, next to the app): `TITLE.PKD GYM.PKD LEVEL1.PKD LEVEL2.PKD TITLE.SCR TRACKS.AD4`.
These are the files the GBA port uses (`src/platform/gba/data/`, made by
`src/platform/gba/packer`). Settings, bindings and saves go to the app's private folder.

## Saves

- **Manual save** (passport -> Save Game / Load Game -> Current Position) goes to
  `savegame.dat`, one slot as on the GBA.
- **Quick resume:** when the app goes to the background (task switch, call, lock)
  or quits during play, the game is also written to `resume.dat`, and the next
  launch continues from there straight away. The manual save is never touched.
  Going back to the title (passport -> Exit to Title) deletes the resume point,
  and nothing is written on the title screen, in cutscenes or after Lara dies.
- Both are written to a temp file, read back, then swapped in, with the previous
  file kept as `.bak`; a damaged file falls back to the `.bak`.

## Controls

Keyboard (all rebindable, two keys per action, in the in-game menu):
arrows or W/A/S/D move/turn, E or Ctrl action/shoot, Space jump, Shift walk, L look,
Q draw weapons, R roll, Enter/Tab inventory, F free camera, 1-4 pick a weapon
(Fn + the top-row letter on the E7).
Left soft key / Esc / Back / F1 opens the menu. Keypad Enter counts as Enter.
A key or touch button tapped and released between two 30 Hz game steps still
counts for the next step. The game's own Controls ring item (GBA Rumble /
Swap A B) is hidden; the bindings are in the menu.

Sliding the keyboard open pauses the game and shows the current bindings
(read from the HWRM grip status, P&S `0x10205047/0x101`); any key continues,
Backspace or "Change keys" goes to the rebinding page. Menu -> **Show keyboard
controls** opens the same panel. With touch controls on "Auto", the buttons hide
while the keyboard is open and come back when it is closed; the two touch sticks
stay active.

Touch: left half = floating move stick (up/down = forward/back, left/right = turn),
right half = floating look stick (holds Look and steers the view) wherever there is
no button; buttons ACTION / JUMP / DRAW / ROLL / WALK / LOOK / MENU, top-left button = menu.
Menu -> **Sticks** swaps the halves (look left / move right).
Menu: touch controls off/auto/always (auto hides them while the keyboard is used),
opacity, size, **Move touch buttons** (drag, Esc to finish), key bindings
(tap a slot, press a key; Backspace clears), resolution, smooth upscaling, sound/music.

## Layout

    e7/render_gl.cpp   GLES2 renderer (rooms, meshes, sprites, shadows, 2D UI, backgrounds)
    e7/e7_engine.cpp   osXXX layer, 30 Hz stepping, mixer pull
    e7/e7_qt.cpp       frame present, keyboard + bindings, touch overlay/editor, in-GL menu, QAudioOutput
    e7/e7_host.h       C ABI between the two

The menu is drawn into the GL surface on purpose: a native fullscreen Qt dialog over
the GLES surface leaves the EGL context unusable on Symbian.

## Profiling build

`touch sources/OpenLara/E7_PROFILE` then `make openlara` builds with workload counters
(`render_gl.cpp`, `E7_PROFILE`): every 30 frames `C:/data/openlara/prof.log` gets the
per-frame average/max of rooms, triangles, CPU-transformed vertices, draw calls,
streamed / patched bytes and rasterized pixels (overdraw). In game, key **4** sweeps
the camera through every room of the level (8 directions each, one line per view in
`sweep.log`), key **3** loads level 2. Delete the marker file for a normal build.
