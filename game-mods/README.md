# Gamepad support for commercial games

Small libraries that let a Symbian game from your own installer read a DualShock 3 over Bluetooth, without a system service. They use
the driver in [common/e7pad](../common/e7pad/STRATEGY.md). R3 or the L key switches between fixed screen brightness levels.

| Folder | Games | How it works |
|---|---|---|
| `nativepad` | native games that poll the keypad or touch screen | `nativepad.cpp` becomes a DLL that stands in for one system library; `patch.py` renames that import in your exe |
| `nfspad` | NFS Shift HD | `nfspad.cpp` becomes `e7p.dll`; `patch.py` links it into your copy |

`nfspad/patch.py` starts from an exe that accepts a changed `.s3e` file. How to make one is not published here, because it means disabling
the engine's own integrity check.

The order is: unpack your own package, `build.sh` (inside `make shell`), `patch.py` on your exe, `mkpkg.py` and `pack.sh`. Each script says at
the top what it takes. Keep the results to yourself: a patched game is still the publisher's game.
