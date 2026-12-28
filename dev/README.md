# Starting points and test apps

| Folder | |
|---|---|
| `hello` | the smallest Qt Quick app; copy this to begin |
| `sensors` | accelerometer and GPS through Qt Mobility |
| `padtest` | shows every input of a Bluetooth gamepad, with the raw report |
| `hidprobe` | [looks for the phone's hidden Bluetooth HID driver](hidprobe/README.md) |
| `lockprobe` | opens the lock-code dialog on demand, to test the [restyled lock screen](../firmware/README.md) |
| `hlstest` | [plays HLS video through the phone's own player](hlstest/README.md) |
| `cxxtest` | self-test of the C++ library in the `nokia-cxx` image |

## A new app

```sh
cp -r dev/hello apps/myapp && mv apps/myapp/hello.pro apps/myapp/myapp.pro
```

In the `.pro` set `TARGET` to the folder's name and give `TARGET.UID3` a number of its own between `0xE0000000` and `0xEFFFFFFF`. List only the
capabilities you use. If the app calculates a lot, add the compiler flags from [the hardware notes](../docs/hardware-notes.md#compiler):
the defaults are very slow.
