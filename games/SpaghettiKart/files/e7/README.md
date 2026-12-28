# SpaghettiKart on the Nokia E7

The SpaghettiKart PC port (libultraship) built for Symbian^3 / Anna / Belle:
GLES2 renderer, Qt frontend with touch + QWERTY input and QAudioOutput.

## Build

```
make cxx-image          # once: the nokia-cxx toolchain (hosted GCC 14 libstdc++)
make spaghettikart      # game + libultraship -> build/spaghettikart-e7, then out/SpaghettiKart.sis
```

## Game data (from your own ROM, made on a PC)

The phone can't run the asset extractor, and no game data is in the package.
On a PC, from a Mario Kart 64 (USA) ROM you own
(SHA-1 `579c48e211ae952530ffc8738709f078d5dd215e`):

* either run the desktop SpaghettiKart once and point it at the ROM; it writes
  `mk64.o2r` next to itself and ships `spaghetti.o2r`,
* or build Torch (`sources/SpaghettiKart/torch`, `-DUSE_STANDALONE=ON -DBUILD_MK64=ON`)
  and, in `sources/SpaghettiKart` with the ROM saved as `baserom.us.z64`:

  ```
  torch header -o baserom.us.z64
  torch o2r baserom.us.z64 --additional-files meta/mods.toml   # -> mk64.o2r
  torch pack assets spaghetti.o2r o2r                           # -> spaghetti.o2r
  ```

Copy `mk64.o2r` and `spaghetti.o2r` to `E:\data\SpaghettiKart\` (mass memory;
`F:` or `C:` work too). Settings and saves are written to the same folder.

## Controls

Keyboard (rebindable in the menu, two keys per action):
K / Shift = accelerate (A), J / Ctrl = brake (B), L / Z = item (Z),
Space / I = hop/drift (R), WASD or the arrow keys = steer, Enter / P = Start,
Q = L, T G F H = C buttons. The Menu key (or Esc) opens the settings menu,
which pauses the game. Sliding the keyboard open shows the bindings.

Touch: a floating steering stick on one half (where the thumb lands) and
icon buttons on the other: accelerate, brake, item, hop/drift, start; the
top-left button opens the menu. "Steer left / Buttons right" mirrors the
layout; "Move touch buttons" drags them; "Auto" hides the buttons while the
keyboard is in use (the stick stays).

Button prompts follow your keys: while you play with the keyboard, the
title screen's "PUSH START BUTTON" reads "PRESS ENTER" and the data screen's
"A BUTTON SEE DATA / B BUTTON EXIT" shows the keys bound to accelerate and
brake (e.g. "K SEE DATA  J EXIT"). Touching the screen switches them back to
the N64 buttons. With the touch buttons Off or Hidden, the keys are always
shown. A quick key tap (shorter than a frame) is no longer lost.

Menu options: touch buttons (off / auto / always), opacity, size, layout,
key bindings, resolution (640x360 / 480x270 / 320x180), anti-aliasing
(off / FXAA / 1.5x supersampling), textures (N64 3-point / smooth /
pixelated), model detail (N64 LOD / always high), frame rate (30 / 60
interpolated). Saved in `e7.ini` next to the game data.

The frontend sends each action as the scancode of SpaghettiKart's own
keyboard mapping (Shift, Ctrl, Space, Z, Q, Enter, arrows, T/G/F/H), so
leave that mapping at its defaults in the ImGui input editor.

## Notes for the port

* `USE_GLES2` in libultraship's OpenGL backend: GLSL 100 shaders, no MSAA,
  no sRGB, no depth readback (`GetPixelDepth` returns far), blits as textured
  quads, 16-bit depth.
* The race memory pool is 24 MB from the heap instead of 256 MB of `.bss`.
* No `thread_local` (no thread pointer on Symbian): stb and BS::thread_pool's
  `this_thread` info are plain globals.
