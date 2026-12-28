# Moonlight for the Nokia E7

A native GameStream/Sunshine client (Moonlight protocol) for the E7 and other
Symbian^3/Anna/Belle phones. Everything runs on the phone, with no PC-side bridge:

| Part | Where |
|---|---|
| Streaming protocol: RTSP, ENet control, RTP video/audio, Reed-Solomon FEC, encrypted input | `third_party/moonlight-common-c` (upstream, unmodified) |
| TLS 1.2/1.3, X.509, RSA, AES-GCM (PSA crypto) | `third_party/mbedtls`, configured by `e7/mbedtls_e7_config.h` |
| Open C gaps (`poll`, `netinet/tcp.h`, `aligned_alloc`, `in6addr_any`, ENet's allocator table) | `e7/compat/` |
| Host discovery (mDNS `_nvstream._tcp`) | `src/discovery.cpp` |
| Pairing, server info, app list, box art, launch/resume/quit | `src/gamestream.cpp`, `src/httpclient.cpp`, `src/identity.cpp` |
| Stream session, touch/keyboard input, stream menu | `src/session.cpp`, `src/streamview.cpp` |
| On-screen gamepad and its layout editor | `src/gamepadoverlay.cpp` |
| Wake-on-LAN | `src/discovery.cpp` |
| **Hardware H.264 decoding** | `src/symbian/videodecoder_symbian.cpp` |
| Audio: Opus (fixed point, ARMv6 inline asm) → `CMdaAudioOutputStream`; volume keys via RemCon | `third_party/opus`, `src/session.cpp`, `src/symbian/audiooutput_symbian.cpp` |
| Rumble on the vibration motor (`CHWRMVibra`) | `src/symbian/rumble_symbian.cpp` |
| UI (landscape, box-art tiles) | `qml/main.qml`, `src/controller.cpp` |

## Build

```sh
make moonlight          # libmoonlight.a (make moonlight-lib), then out/moonlight.sis
make eka-run SIS=out/moonlight.sis EKA_DEVICE=RM-626 EKA_SHOW=1   # emulator in a window
docker/scripts/eka-api.sh POST /apps/0xE1A57080/launch
```

The app writes its log to `C:\Data\moonlight-log.txt`. In EKA2L1 that file is in the
`eka` container at `/root/.local/share/EKA2L1/data/drives/c/Data/`. The toolbar's
**Log** button shows it too.

For discovery to reach real PCs from the emulator, run it on the host network:
`EKA_NET=host`. The default Docker bridge does not pass multicast.

## Hardware decoding

The decoder uses DevVideo (`CMMFDevVideoPlay`):

1. `FindDecodersL("video/h264")` picks the accelerated decoder. On the E7 this is the
   Broadcom BCM2727 "IVE" hardware device (`ivevideodecodehwdevice.dll`).
2. It selects the NGA post-processor (`ngapostprochwdevice.dll`).
3. It asks the post-processor for its surface interface, `MMMFVideoSurfaceSupport`
   (UID `0x1028340E`), and calls `MmvssUseSurfaces()`.
4. When the surface is created, `RWindow::SetBackgroundSurface()` puts it behind the
   stream window, which stays transparent.

Decoded frames never reach the CPU. That interface is not in the public SDK. Its UID
and method order were read from the E7 firmware itself: the post-processor's
CustomInterface UID table and its `Mmvss*` trace strings.

moonlight-common-c delivers each frame (one H.264 access unit) on its own thread. The
frames go through a 3-deep queue to the GUI thread, which owns DevVideo. On overflow,
the queue is flushed and the server is asked for an IDR frame.

At setup, `[devvideo]` lines in the log list every decoder, post-processor, format and
surface event. That is what to read on the phone if video doesn't show.

## Using it

- **Screens**: the main page shows only the PC and its game tiles.
  - The magnifier opens **Find PC**: a LAN search (mDNS) plus a field for typing
    an address.
  - The cog opens **Settings**: resolution, frame rate, bitrate and the touch
    controls.
- **Finding the PC**: the first start searches the LAN. If exactly one PC answers,
  the app connects to it.
- **Tiles**: tap a game to start it. Tapping the running game resumes it. Tapping
  another game asks "Quit X and start Y?". Long-press a tile for Resume / Quit.
- **Offline PCs**: the app polls the PC every 5 s over plain HTTP. When the PC stops
  answering, the tiles dim and a banner offers **Wake PC** (Wake-on-LAN; the MAC
  is learned on the first connection) and **Retry**.
- **Touch controls** (settings cog → Touch):
  - **Gamepad** shows an Xbox-style overlay: two sticks, D-pad, A/B/X/Y, LB/RB,
    analog LT/RT, Back/Start and Menu. L3, R3 and Home are hidden by default.
    Touches outside the controls drive the PC's mouse.
  - **Mouse** turns the overlay off.
  - **− / +** set the overlay opacity.
  - **Edit layout**: drag a control to move it. The bar sets size, opacity,
    hide/show and reset. The layout is kept in the app's settings.
- **Sound** (settings cog → Sound and vibration): volume, also on the phone's
  side keys during a stream. Audio is kept within ~100 ms of the picture: if
  more piles up, the oldest is dropped.
- **Vibration**: the game's rumble drives the phone's motor (the stronger of
  the pad's two motors sets the strength). It can be switched off. It also
  stays off when vibration is off in the phone's profile.
- **Leaving the app** (task switcher, home key, a call) closes the stream after
  1 s, as Moonlight does. The game keeps running on the PC; tap it to resume.
- **Stream menu**: the gamepad's **Menu** button (or Ctrl+M) opens Disconnect,
  Quit game, Edit controls and Hide/Show controls. Ctrl+Backspace disconnects.

## Porting notes (things that were not obvious)

- **SIGPIPE**: Open C's `sigaction()` fails, and moonlight-common-c treats that as
  fatal. `e7_compat.h` makes the SIGPIPE call a no-op. Open C reports a closed
  socket as EPIPE, not as a signal.
- **ENet UDP**:
  - Open C has no `sendmsg`/`recvmsg` packet info, so ENet is built with
    `NO_MSGAPI`.
  - `MSG_NOSIGNAL` is defined as 0, because the socket server rejects the flag.
  - ENet's `recvfrom()` is preceded by a zero-timeout `select()`
    (`enet_unix_e7.h`), so it never relies on `O_NONBLOCK`.
  - Without that, the control stream handshake stalled under EKA2L1.
- **EKA2L1 limits**:
  - It does not draw translucent top-level windows. It also draws native child
    windows with portrait coordinates.
  - So the stream view is a non-native child of the main window until a stream
    needs a surface.
  - It is opaque until the video surface attaches.
  - It rotates its own drawing when its window is portrait.
- `make E7_NET_TRACE=1` (in `Makefile.symbian`) logs every socket call of the
  streaming library to `C:\Data\net-trace.txt`.

## Status

- Tested against Sunshine (protocol 7.1) from the emulator:
  - discovery, pairing (TLS 1.3), app list with box art;
  - quit-and-start, resume;
  - the full stream handshake (RTSP, ENet control, video/audio/input streams);
  - audio and video packets arriving.
- Video:
  - In EKA2L1, DevVideo finds the BCM2727 decoder: High profile up to level 3.1,
    1280x720. `Initialize()` then returns -5, because the chip is not emulated.
    The app shows the error and ends the stream, as Moonlight does.
  - Real decoding needs the phone.
- Audio: decoding and the output path are in. In EKA2L1 the stream opens
  (48 kHz stereo), but the container has no sound device, so nothing is heard.
  Hearing it needs the phone.
- Rumble and closing the stream on leaving the app need a live stream, so they
  are untested until the phone.
- Debug switches, in `C:\Data\.config\moonlight\moonlight.conf` under `[debug]`:
  - `audioTest=true` plays a 2 s tone at start-up through the stream audio path.
  - `keepStreamWithoutVideo=true` keeps a stream running after a decoder error,
    to test audio and input in the emulator.
- Gamepad input has not been tested in a live stream. The emulator ends every
  stream at the decoder error.
