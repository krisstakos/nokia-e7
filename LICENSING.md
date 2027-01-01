# Licensing

Two rules keep this repository clean:

1. **Other people's code is not stored here.** Programs and libraries are git submodules that point at their authors' repositories. The
   exceptions are a few small files listed [below](#third-party-files-in-this-repository), each with a licence that allows it.
2. **No game data, ROMs, firmware or packages.** `make check` refuses them, along with secrets.

## Which licence applies where

| Folder | Licence |
|---|---|
| everything not listed here | [MIT](LICENSE) |
| `firmware/` | GPL-3.0-or-later; `tools/e32decomp.py` contains a port of code from [EKA2L1](https://github.com/EKA2L1/EKA2L1) |
| `docker/eka2l1/` | GPL-3.0-or-later (patches to EKA2L1) |
| `apps/s60-maps/` | GPL-3.0, like the original; `HTTPClient.patch` is MIT |
| `games/quake2/`, `games/Quake-III-Arena/` | GPL-2.0-or-later, like the originals |
| `games/halflife/` | our files and the engine patch: GPL-3.0-or-later. `mainui.patch`: GPL-2.0-or-later, some files GPL-3.0-or-later. `freevgui.patch`: BSD-3-Clause. `library_suffix.patch` and `hlsdk-portable.patch` (one build header): Unlicense |
| `games/smb/` | GPL-3.0, like the original |
| `games/OpenLara/` | BSD-2-Clause, like the original |
| `games/tarzan/rt/musyx.c`, `musyx_lut.h` | GPL-2.0-or-later, derived from [mupen64plus-rsp-hle](https://github.com/mupen64plus/mupen64plus-rsp-hle), © Bobby Smiles. The rest of `games/tarzan/` is ours (MIT) |
| `games/NFSIISE/` | MIT, like the original wrapper |
| `games/c2c/pcsx_rearmed.patch` | GPL-2.0-or-later |
| `libultraship.patch` (in three games) | MIT, like the original |
| `games/goldeneye-pc-port/`, `games/PaperBoat/`, `games/Shipwright/`, `games/SpaghettiKart/`, `games/sm64/`, `games/c1/`, `games/c2c/` | our own files and lines: MIT. This gives you no rights to the originals, see below |

Patches start with a header naming the original, its commit and the licence. Every file changed by a patch counts as a modified version,
made in 2026.

## Ports of decompiled and unlicensed programs

Seven games build on projects that rebuilt a commercial game's source code: `c1`, `c2c`, `sm64ex`, SpaghettiKart, Ship of Harkinian, PaperBoat
and goldeneye-pc-port. SMB-Vanilla is similar. Several publish no licence for their code, which means nobody has permission to republish it, us included.
Others license their own work but cannot speak for the game's owner. So:

- An ordinary patch quotes the original around each change. For these projects we store an `upstream.delta` instead, with line numbers and the lines
  *we* wrote. It is useless without the original, which `tools/port.py` gets from its authors.
- About one line in twenty of ours also occurs somewhere in the original file. Those are common lines such as closing calls, or lines that moved.
- Do not ask the original authors for help with these versions.

## May I pass on a package I built?

Building for yourself is one thing; giving the `.sis` to others makes you a distributor. In short:

| Package | |
|---|---|
| our own apps | yes, together with the notices of the libraries inside |
| Moonlight, S60Maps, Quake II, Quake III Arena | yes, under the GPL: with the complete source code, and without game data |
| Tomb Raider (OpenLara) | yes, with its BSD notice and without level files |
| Half-Life | no: the Half-Life SDK licence (free of charge only) and the engine's GPL ask for different things |
| all other games here, patched commercial games, and firmware | **no**: they contain or rebuild somebody else's program |

This is our reading of the licences, not legal advice.

## Third-party files in this repository

| File | From | Licence |
|---|---|---|
| `apps/e7ssh/src/crypto/tweetnacl.*` | [TweetNaCl](https://tweetnacl.cr.yp.to) | public domain |
| `apps/e7ssh/src/fonts/spleen.h` | made from [Spleen](https://github.com/fcambus/spleen), © Frederic Cambus | [BSD-2-Clause](apps/e7ssh/src/fonts/SPLEEN-LICENSE) |
| `apps/torrent/certs/cacert.pem` | Mozilla's certificate list, converted by curl | [MPL-2.0](LICENSES/MPL-2.0.txt) |
| `common/homewidget/hs/hsdataobserver.h` | Nokia, Symbian platform | [EPL-1.0](LICENSES/EPL-1.0.txt) |
| interface declarations in `apps/radio/src/symbian/fmtuner_symbian.cpp` | Nokia, Symbian platform (`mmmw`) | [EPL-1.0](LICENSES/EPL-1.0.txt) |
| parts of `games/sm64/files/src/pc/e7/gfx_e7.c` | Fast3D renderer, © Emill, MaikelChan | [MIT](games/sm64/fast3d.LICENSE) |

## Submodules

| Submodule | Licence |
|---|---|
| `third_party/mbedtls` | Apache-2.0 or GPL-2.0-or-later |
| `third_party/opus` | BSD-3-Clause |
| `third_party/quirc` | ISC |
| `third_party/spleen` | BSD-2-Clause |
| `third_party/moonlight-common-c` | GPL-3.0, so the Moonlight package as a whole is GPL-3.0 |
| `third_party/pcsx_rearmed` | GPL-2.0-or-later |
| `third_party/bthid-s60` | MIT, except two headers its LICENSE names |
| `sources/xash3d-fwgs` | GPL-3.0-or-later in most files; each file says |
| `sources/hlsdk-portable` | [Half-Life 1 SDK licence](games/halflife/hlsdk-portable.LICENSE): free of charge only |
| `sources/quake2`, `sources/Quake-III-Arena` | GPL-2.0-or-later |
| `sources/s60-maps`, `sources/SMB-Vanilla` | GPL-3.0 |
| `sources/OpenLara` | BSD-2-Clause |
| `sources/NFSIISE` | MIT for the wrapper only; not for the translated game code it fetches |
| `sources/goldeneye-pc-port` | MIT for the port layer only, see its NOTICE |
| `sources/PaperBoat` | CC0-1.0 |
| `sources/Shipwright` | no licence for the code; its own artwork is CC-BY-NC-4.0 |
| `sources/SpaghettiKart`, `sources/c1`, `sources/c2c`, `games/sm64/sm64ex` | no licence published |

The toolchain image downloads Nokia's Symbian^3 SDK and Qt SDK from archive.org. They come with Nokia's own licence terms and are not
part of this repository.

Do you own something here and disagree with how it is used? Open an issue and it will be taken out.
