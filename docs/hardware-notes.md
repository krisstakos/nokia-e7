# What the Nokia E7 really does

Measured on a real E7 (RM-626, Belle) while building these apps. Emulators and the Qt Simulator hide most of it.

## Compiler

- qmake's defaults for Symbian compile C with **no optimisation** and software floating point. QR decoding ran about 20 times too slowly. In the `.pro`:

  ```
  symbian {
      QMAKE_CFLAGS   += -O2 -march=armv6 -mtune=arm1136j-s -mfpu=vfp -mfloat-abi=softfp
      QMAKE_CXXFLAGS += -O2 -march=armv6 -mtune=arm1136j-s -mfpu=vfp -mfloat-abi=softfp
      QMAKE_ELF2E32_FLAGS -= --fpu=softvfp
      QMAKE_ELF2E32_FLAGS += --fpu=vfpv2
  }
  ```

  Delete `build/<app>` afterwards; changed flags do not rebuild old objects. Check with `objdump` that calls to `__aeabi_d*` are gone.
- `rint()` and friends are real function calls. In a hot loop, round by hand.
- ARMv6 has no integer division. In pixel loops, multiply and shift.

## Memory and threads

- The main thread's stack is **80 KB at most**. A port that crashes while loading a level may be overflowing it. Measure with `qemu-arm -s`; run the engine
  on a heap block by switching the stack pointer (`e7_on_stack` in `games/halflife/e7/qt/main.cpp`).
- `std::thread` in the `nokia-cxx` image gets about **8 KB** of stack unless you wrap `pthread_create` (see `SpaghettiKart.pro`).
- In the same image, `shared_ptr` counters and 8-byte atomics take a global mutex; a lock and unlock costs about 68 µs. Reading the clock costs about
  90 µs. `games/SpaghettiKart/files/e7/e7_atomics.c` replaces both.
- Never block the Qt GUI thread on the drawing thread: swapping buffers needs the GUI event loop, so both stop for good.

## Graphics (VideoCore III, OpenGL ES 2)

- **Division in fragment shaders is inexact.** `48.0/16.0` comes out just under 3, so `floor(x/n)` and `mod` are off by one on exact multiples. Use
  `floor((x+0.5)/n)`.
- The GPU has 32 MB in total. Keep textures well under 20 MB and prefer 16-bit formats. One game got `GL_OUT_OF_MEMORY` at about 870 textures and
  12.6 MB.
- It is weak at filling pixels. Two dependent texture reads per pixel over the full screen gave 9–25 frames a second. FXAA cost 20–26 ms a frame, 4× MSAA far
  more.
- Refilling one vertex buffer for every batch stalls the driver (about 60 ms a frame at 160 batches). Client-side vertex arrays were faster.
- `glReadPixels` every frame costs more than it looks. Do it every few frames.
- A drawing thread that died looks like a GPU hang. Log `RThread::ExitType` before blaming the GPU.

## Clock

- `QElapsedTimer::elapsed()` can return garbage in its upper 32 bits (4295001624 for 34328 ms, seen in the emulator). Cast it to `int` before you compare.

## Keyboard

- `QKeyEvent::key()` returns the **Fn-layer** character for many keys. Use `nativeScanCode()`; `common/e7input` does.
- While a finger is on the screen, no key press arrives at all. The phone drops them below the window server. Games have to offer either touch or keys.

## Camera

- Fixed focus, digital zoom, LED video light.
- The viewfinder reports 480×360 for a 640×480 request, but frames arrive as 640×480 RGB32 with an undefined alpha byte.
- Video frames: YUV420 planar, 640×480, 15 frames a second, two buffers at most; works next to the viewfinder.

## Network

- Wi-Fi scans through `RConnectionMonitor` often fail with -16 (server busy). Ask again every 2 seconds; the first success took from 10 seconds to over a
  minute.

## Finding slow code on the phone

`games/SpaghettiKart/files/e7/qt/main.cpp` has a sampling profiler (`samplerMain`) that needs no special capability. A second thread reads the game thread's
registers every 3 ms with `RThread::Context`, tells running from waiting by its CPU time, and writes `samples.bin`. `e7/prof/samples.py` turns that into
function names. When a frame takes much longer than the thread's CPU time, start here.

## Firmware settings

Many "tweaks" on the web do nothing on this firmware, because no program reads the key. Among them are the CPU limit in `10283344`, the menu physics in
`20021192` (mass, gravity, friction), and MTU and background scan in `101f8e44`. Nokia's published source differs from what was shipped, so check the binary.
The settings page of the [web editor](../firmware/webeditor/README.md) lists only keys that a program was seen to read.
