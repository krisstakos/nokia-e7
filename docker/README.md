# Toolchain, Simulator and emulator

Everything runs in Docker images built from this folder. The host needs Docker with BuildKit (rootless works), `make` and `wget`.

| Image | Made with | For |
|---|---|---|
| `nokia-qt` | `make image` | GCC 14.2 for `arm-none-symbianelf`, Symbian^3 SDK 1.0, Qt 4.7.4 with Qt Quick 1.1 and Mobility 1.2.1, GnuPoc tools |
| `nokia-cxx` | `make cxx-image` | the same plus a full C++ library (`std::thread`, exceptions, containers) for the bigger ports |
| `nokia-sm64` | `make sm64-image` | the same as `nokia-qt` plus Python 3.11 for Super Mario 64's asset tools |
| `nokia-sim` | `make sim-image` | Qt Simulator |
| `eka2l1` | `make eka-image` | EKA2L1, an emulator of the phone itself, with [our patches](eka2l1) |
| `nokia-sm64prof`, `nokia-skprof` | see the top of each Dockerfile | counting instructions of the ports under `qemu-arm` |

`make vendor` downloads three archives (3.4 GB) from archive.org. Nokia's servers are gone, so keep a backup of `vendor/`. Plan for 5 GB of disk space for `nokia-qt`.

Apps link against Qt 4.7.4 and also run on Belle's Qt 4.8.

## Testing on the PC

**Qt Simulator** (`make sim APP=hello`) runs an x86 build. In the Qt Simulator Control window choose the Nokia N8, which has the E7's 640×360 screen. It cannot
show problems of the real phone: memory, capabilities, ARM crashes.

**EKA2L1** runs the real `.sis` on the phone's real firmware, which you bring yourself: the folder with the `.vpl` and `.fpsx` files.

```sh
make eka-image
make eka-device FW=~/fw/RM-626
make eka-run SIS=out/hello.sis EKA_DEVICE=RM-626
docker/scripts/eka-api.sh POST /apps/0xE1A57001/launch
make eka-shot                                             # -> out/eka.png
docker/scripts/eka-api.sh POST /input/touch '{"x":180,"y":320}'
make eka-stop
```

It has no camera and no sensors. S60Maps needs two empty files in `.eka/data/drives/e/data/S60Maps/` there: `nothread.on` and `nocompass.on`.

## Signing

Packages are signed with Qt's self-signed certificate. To use your own, put it in `keys/` (ignored by git):

```sh
mkdir -p keys
openssl req -x509 -newkey rsa:2048 -nodes -days 7300 -subj "/CN=me" -keyout keys/selfsigned.key -out keys/selfsigned.cer
```
