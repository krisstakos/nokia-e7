# SMB Vanilla for the Nokia E7

Super Mario Bros / Lost Levels (the decompiled core in `src/smbcore`) on
Symbian^3 / Anna / Belle. Keyboard only, picture stretched over the whole
640x360 screen.

**You need your own ROM.** Copy `smb.nes` (or `smb2j.fds` for Lost Levels) to
`E:\smb\` on the phone. Also looked for in `E:\data\smb`, `C:\data\smb`, `E:\`,
`C:\data` and the app's private folder. `smb.nes` wins if both exist.

## Build

```sh
make smb          # -> out/smb.sis   (needs the nokia-cxx image)
```

`make smb-lib` cross-compiles smbcore (both games), the software rasterizer,
Nes_Snd_Emu and `e7_game.c` into `build/smb-e7/libsmb.a`. `games/smb/smb.pro` is
the Qt frontend (`qt/main.cpp`): fullscreen GLES2 quad, QWERTY keys,
`QAudioOutput`.

## Keys

| NES    | E7 keyboard                  |
|--------|------------------------------|
| D-pad  | arrow keys or W A S D        |
| A      | L, K or Space (jump)         |
| B      | J, H or Ctrl (run / fire)    |
| Start  | Enter                        |
| Select | Shift, Tab or Backspace      |
| -      | F: stretch to fill / NES shape |

A key tap shorter than one frame still counts. The game pauses and mutes when
the app goes to the background.

## Notes

- 60.1 Hz like the NES. If the phone falls behind, up to 3 frames per tick run
  with drawing skipped (logic and sound keep going), so speed stays right.
- Saves: only the Lost Levels "games beaten" counter, in `progress.txt` in the app's private folder (`C:\private\E1A57040`). Nothing mid-level is saved.
