# hlstest: HLS on the Nokia E7 with hardware decoding (spike)

The E7's media player can't play HLS, but it does decode H.264 + AAC in
hardware and can play RTSP. So this app does the HLS part itself and serves the
result to the phone's own player on 127.0.0.1:

```
HLS (http) ─► HlsClient ─► TsDemuxer ─► StreamEngine ─► RtspServer 127.0.0.1:8554
 playlists,    segments,     H.264 AU +     timestamps,      RTP: H.264 (FU-A),
 AES-128       one at a time  AAC/MP2 PES   SPS check        AAC (LATM/generic), MPA
                                                              │ RTSP/RTP (UDP or TCP)
                                       QML Video / RealPlayer ◄┘  → hardware decoder
```

The app's own CPU work is downloading and repackaging (tens of kB/s of bookkeeping).
Decoding and drawing happen in the phone's video hardware.

## Build / install

```sh
make sis APP=hlstest          # -> out/hlstest.sis (self-signed, UID 0xE1A57050)
```

## What to test on the phone

1. **Load** a preset, then tap a quality level. Start with **Vodobox → 360p**
   (Constrained Baseline 640×360, the E7's screen size).
2. Tap the video to show or hide the diagnostics. Its lines are:
   status · video (profile/level/size/interlacing) · audio · network/buffer ·
   `RTSP: <server state> · player: <QML player state>` · player error.
3. If there's no picture:
   - `RTSP: idle`: the player never connected. Try **RealPlayer**, which opens
     the same rtsp:// URL in the phone's stock player.
   - `RTSP: playing` but no picture or sound: try **AAC as: generic**, then Back
     and pick the variant again. If it still fails, try **Burst 6 s**.
4. Then go up in quality: Vodobox 480p/720p (Main), Mux 480p/720p (High@3.1) and
   1080p. That shows what the hardware decoder accepts.
5. **Log** shows the log on screen. The full log is in `C:\Data\hlstest\log.txt`.
   **Save segment** writes the next raw segment to `C:\Data\hlstest\segment.ts`
   for `ffprobe`.

## Desktop harness

`hosttest/` builds the same engine without a GUI, in the `nokia-sim` image, so
ffmpeg can check the RTSP output:

```sh
docker run --rm -e HOME=/tmp -v $PWD:/work nokia-sim bash -c \
  'export PATH=/opt/QtSDK/Simulator/Qt/gcc/bin:$PATH; mkdir -p /work/build-sim/hosttest &&
   cd /work/build-sim/hosttest && qmake /work/dev/hlstest/hosttest/hosttest.pro && make'
docker run --rm --network host -v $PWD:/work nokia-sim bash -c \
  'LD_LIBRARY_PATH=/opt/QtSDK/Simulator/Qt/gcc/lib /work/build-sim/hosttest/hosttest <hls-url> [variant|-1] [port] [generic]'
ffmpeg -rtsp_transport udp -i rtsp://127.0.0.1:8554/live -t 20 -f null -
```

Checked this way: AES-128 HLS, UDP and TCP-interleaved, LATM and generic AAC,
A/V offset preserved, real-time pacing; real CDN streams (mux.dev High@3.1,
vodobox Baseline). In EKA2L1 the app runs on E7 firmware up to the hand-off
(playlist, segments, demux). EKA2L1 has no streaming player, so playback itself
needs the device.
