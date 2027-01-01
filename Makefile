# Everything Symbian-related happens inside Docker images; run `make` for this list.
#
# help: Set up (once)
#   make vendor          download the archived Nokia SDKs into ./vendor (~3.4 GB)
#   make image           nokia-qt: the toolchain (GCC 14, Symbian^3 SDK, Qt 4.7.4)
#   make cxx-image       nokia-cxx: nokia-qt + a full C++ library, for the bigger ports
#   make sm64-image      nokia-sm64: nokia-qt + Python 3.11, for Super Mario 64
# help: Build
#   make sis APP=hello   any app or game with a .pro -> out/<name>.sis (self-signed)
#   make fetch APP=quake2   check out a port's submodules and apply our changes (builds do it too)
#   make q2 | q3 | openlara | halflife | nfs2se | goldeneye | sm64 | smb | spaghettikart
#        | paperboat | shipwright | c1 | c2c | bounce | bounce-endless | tarzan
#   make s60maps | moonlight | torrent | secuistyle
#   make shell           a shell inside the toolchain image
# help: Run it on the PC
#   make sim-image       once: the Qt Simulator;      make sim APP=hello
#   make eka-image       once: the EKA2L1 emulator;   make eka-device FW=<firmware folder>
#   make eka-run SIS=out/hello.sis; make eka-shot; make eka-stop
# help: Change a firmware
#   make rofs-editor     the web editor on http://127.0.0.1:8626 (firmware/webeditor)
# help: Keep the repository clean
#   make save APP=quake2 write edits made in a port's checkout back into its recipe
#   make check           no secrets, game data or firmware among the files git would take

.PHONY: help
help:
	@sed -n 's/^# help: \(.*\)/\n\1:/p; s/^#   \(make .*\)/  \1/p; s/^#\(        |.*\)/ \1/p' Makefile

IMAGE  ?= nokia-qt
APP    ?= hello
DOCKER ?= docker
# Rootless Docker already maps container root to you; otherwise run as your uid
# so build outputs aren't root-owned.
USERFLAG := $(shell $(DOCKER) info -f '{{.SecurityOptions}}' 2>/dev/null | grep -q rootless || echo "-u $$(id -u):$$(id -g)")
# where the app with this name lives: apps/, dev/, games/ or, for a port, sources/
APP_DIR = $(patsubst %/,%,$(dir $(firstword $(wildcard $(foreach d,apps dev games sources,$(d)/$(APP)/*.pro)))))
RUN     = $(DOCKER) run --rm -t $(USERFLAG) -e HOME=/tmp -v $(CURDIR):/work $(IMAGE)

SDK_URL = https://archive.org/download/symbian-3-sdk-v-1-0-en_202207/Symbian_3_SDK_v1_0_en.zip
QT_URL  = https://archive.org/download/nokia_sdks_n_dev_tools2/QtSdk-offline-win-x86-v1.2.1.exe
SIM_URL = https://archive.org/download/qt-sdk-offline-win-x-86-v-1-2-1/QtSdk-offline-linux-x86_64-v1.2.1.zip

# Simulator window goes to the host X server (XWayland is fine). Add
# `--device /dev/dri` to SIM_FLAGS for GPU rendering if you like.
SIM_DISPLAY ?= $(or $(DISPLAY),:0)
SIM_FLAGS   ?=
SIM_RUN      = $(DOCKER) run --rm -it $(USERFLAG) -e HOME=/tmp -e DISPLAY=$(SIM_DISPLAY) \
               -v /tmp/.X11-unix:/tmp/.X11-unix $(SIM_FLAGS) -v $(CURDIR):/work nokia-sim

.PHONY: vendor image sis shell sim-image sim clean eka-image eka-device eka-run eka-gui eka-shot eka-stop

# ---- EKA2L1: the real .sis on real firmware ----------------------------------
# The emulator's state (installed devices, drives C/E, config, log) lives in
# EKA_DATA. Firmware is not included: get the official one for your phone
# (E7 = RM-626, N8 = RM-596) and point FW at the folder with its .vpl.
# eka-run starts a background container `eka` on a private Xvfb display;
# drive it with docker/scripts/eka-api.sh (taps, keys, text, screenshots).
EKA_DATA    ?= $(CURDIR)/.eka
EKA_PORT    ?= 8765
EKA_XVFB    ?= :58
# EKA_SHOW=1: emulator window on your display (SIM_DISPLAY) instead of Xvfb
EKA_SHOW    ?=
# docker network shared with tileproxy (make tileproxy); created on demand
EKA_NET     ?= nokia
EKA_FLAGS   ?=
EKA_VARIANT ?=
EKA_DEVICE  ?=
SIS         ?= out/$(APP).sis
EKA_RUN      = $(DOCKER) run --rm -v $(EKA_DATA):/root/.local/share/EKA2L1 -v $(CURDIR):/work:ro $(EKA_FLAGS)


vendor:
	mkdir -p vendor
	cd vendor && wget -c --tries=20 --waitretry=10 $(SDK_URL)
	cd vendor && wget -c --tries=20 --waitretry=10 $(QT_URL)
	cd vendor && wget -c --tries=20 --waitretry=10 $(SIM_URL)
	cd vendor && printf '%s\n' \
	  '8b34b9bf6baf932d850229ba527d1067  Symbian_3_SDK_v1_0_en.zip' \
	  'ef3c33cb8c5aa3104a83cec592da8cc1  QtSdk-offline-win-x86-v1.2.1.exe' \
	  '6031138777755663dbdba7c8232a3bf7  QtSdk-offline-linux-x86_64-v1.2.1.zip' | md5sum -c -

image:
	$(DOCKER) build -f docker/Dockerfile -t $(IMAGE) .

# Options for Qt's createpackage. An app can ask for its own in <app folder>/sis-options
# (radio: -d, keep MultimediaDD instead of dropping it, for firmware with the
# install-server patch such as Delight).
SIS_OPTIONS ?= $(shell cat $(APP_DIR)/sis-options 2>/dev/null)
ifneq ($(filter $(APP),stocks stops),)
sis: torrent-lib
endif
ifeq ($(APP),radio)
sis: radio-lib
endif
ifneq ($(wildcard apps/$(APP)/port.toml games/$(APP)/port.toml),)
sis: port-$(APP)
endif
sis:
	@test -n "$(APP_DIR)" || { echo "no app called $(APP) in apps, dev, games or sources"; exit 2; }
	$(RUN) env QT_SIS_OPTIONS="$(SIS_OPTIONS)" /opt/symbian/scripts/build-app.sh $(APP_DIR)

.PHONY: weather-widget
weather-widget:
	python3 apps/weather/widget/build.py out/weather-tile.wgz

shell:
	$(DOCKER) run --rm -it $(USERFLAG) -e HOME=/tmp -v $(CURDIR):/work $(IMAGE) bash

sim-image:
	$(DOCKER) build -f docker/Dockerfile.sim -t nokia-sim .

sim:
	$(SIM_RUN) /work/docker/scripts/sim-run.sh $(APP_DIR) $(APP_ARGS)

clean:
	rm -rf out build build-sim

eka-image:
	$(DOCKER) build -f docker/Dockerfile.eka2l1 -t eka2l1 .

eka-device:
	@test -n "$(FW)" || { echo "usage: make eka-device FW=path/to/firmware-folder"; exit 2; }
	mkdir -p $(EKA_DATA)
	VPL=$$(find "$(FW)" -name '*.vpl' | head -1); test -n "$$VPL" || { echo "no .vpl under $(FW)"; exit 2; }; \
	$(EKA_RUN) -e XVFB=:99 -e EKA2L1_FIRMWARE_VARIANT="$(EKA_VARIANT)" \
	  -v "$$(cd "$$(dirname "$$VPL")" && pwd)":/fw:ro eka2l1 --install-device "/fw/$$(basename "$$VPL")"

eka-run: eka-stop nokia-net
	mkdir -p $(EKA_DATA)
	$(DOCKER) run -d --name eka --network $(EKA_NET) \
	  $(if $(EKA_SHOW),-e DISPLAY=$(SIM_DISPLAY) -v /tmp/.X11-unix:/tmp/.X11-unix,-e XVFB=$(EKA_XVFB)) \
	  -v $(EKA_DATA):/root/.local/share/EKA2L1 -v $(CURDIR):/work:ro $(EKA_FLAGS) \
	  eka2l1 --debug-control-port $(EKA_PORT) $(if $(EKA_DEVICE),--device $(EKA_DEVICE)) --install /work/$(SIS)
	@echo "eka is up: docker/scripts/eka-api.sh GET /status; make eka-shot"

eka-gui: # the emulator's own window on your display, for poking around by hand
	$(DOCKER) run --rm -e DISPLAY=$(SIM_DISPLAY) -v /tmp/.X11-unix:/tmp/.X11-unix \
	  -v $(EKA_DATA):/root/.local/share/EKA2L1 -v $(CURDIR):/work:ro $(EKA_FLAGS) eka2l1

eka-shot:
	EKA_PORT=$(EKA_PORT) docker/scripts/eka-api.sh GET /screenshot > out/eka.png && echo out/eka.png

eka-stop:
	-@$(DOCKER) rm -f eka >/dev/null 2>&1

# ---- ports: submodules + our changes (tools/port.py) --------------------------
.PHONY: fetch save check rofs-editor
fetch: port-$(APP)
port-%:
	@python3 tools/port.py fetch $*
save:
	python3 tools/port.py save $(APP)
check:
	python3 tools/check.py

rofs-editor:
	cd firmware/webeditor && $(DOCKER) compose up -d --build

# ---- restyled lock-code screen (core mod) ------------------------------------
# Builds build/secuistyle/secuistyle.dll. The ROFS editor (firmware/webeditor) mounts
# that folder: tick "Restyled lock-code screen" (or press Update) there, then Build.
.PHONY: secuistyle
secuistyle:
	$(RUN) bash /work/firmware/lockscreen/build.sh /work/build/secuistyle

# ---- sm64ex for the E7 -------------------------------------------------------
# Needs your own ROM at games/sm64/sm64ex/baserom.$(SM64_VERSION).z64; the asset
# tools extract textures/sound from it at build time. Nothing from it is committed.
SM64_VERSION ?= us
SM64_JOBS    ?= $(shell nproc)
SM64_RUN      = $(DOCKER) run --rm -t $(USERFLAG) -e HOME=/tmp -v $(CURDIR):/work nokia-sm64

.PHONY: sm64-image sm64-lib sm64 sm64-clean
sm64-image:
	$(DOCKER) build -f docker/Dockerfile.sm64 -t nokia-sm64 .

sm64-lib: | port-sm64
	@test -f games/sm64/sm64ex/baserom.$(SM64_VERSION).z64 || { echo "missing games/sm64/sm64ex/baserom.$(SM64_VERSION).z64 (your own ROM)"; exit 2; }
	$(SM64_RUN) make -C /work/games/sm64/sm64ex -j$(SM64_JOBS) TARGET_SYMBIAN=1 VERSION=$(SM64_VERSION)
	$(SM64_RUN) python3 /work/games/sm64/qt/mkicon.py \
	  /work/games/sm64/sm64ex/textures/segment2/segment2.05A00.rgba16.png \
	  /work/games/sm64/sm64ex/build/$(SM64_VERSION)_symbian/sm64_icon.svg

sm64: sm64-lib
	$(MAKE) sis APP=sm64 IMAGE=nokia-sm64

# ---- S60Maps (artem78/s60-maps, classic Avkon C++) ---------------------------
# The build script patches a copy of sources/s60-maps in build/s60-maps (case-sensitive includes, CRLF, GCC 14, pkg paths).
# Optional: keys/s60-maps-keys.h = your own inc/ApiKeys.h with real API keys.
# The app asks for Read/WriteDeviceData, which a self-signed .sis can't grant:
# use a hacked phone / CFW (Delight) or sign out/s60maps_unsigned.sis yourself.
.PHONY: s60maps
# S60MAPS_PROXY = default "HTTPS proxy URL" baked into the build (empty: upstream's).
#   emulator:  http://tileproxy:8088/proxy?url=        (make tileproxy; EKA_NET=nokia)
#   real E7:   http://<this PC's LAN IP>:8089/proxy?url=   (TILEPROXY_PORT)
# An existing setting on the phone wins; change it in S60Maps > Settings.
S60MAPS_PROXY ?=
s60maps: | port-s60-maps
	$(RUN) env CFG=$(or $(CFG),urel) S60MAPS_PROXY='$(S60MAPS_PROXY)' FAKE_NETLOC=$(FAKE_NETLOC) /work/docker/scripts/build-s60maps.sh

# ---- tileproxy: our own HTTPS->HTTP proxy for S60Maps (server/tileproxy) ------
# Container `tileproxy` on docker network `nokia` (the emulator reaches it by
# name with EKA_NET=nokia) and on host port TILEPROXY_PORT (the phone over Wi-Fi).
# Tile cache persists in .tilecache/.
TILEPROXY_PORT ?= 8089
.PHONY: tileproxy-image tileproxy tileproxy-stop tileproxy-logs nokia-net
nokia-net:
	@$(DOCKER) network inspect nokia >/dev/null 2>&1 || $(DOCKER) network create nokia >/dev/null

tileproxy-image:
	$(DOCKER) build -t tileproxy server/tileproxy

tileproxy: nokia-net tileproxy-stop
	mkdir -p .tilecache
	$(DOCKER) run -d --name tileproxy --network nokia --restart unless-stopped \
	  -p $(TILEPROXY_PORT):8088 -v $(CURDIR)/.tilecache:/cache tileproxy
	@echo "tileproxy up: http://localhost:$(TILEPROXY_PORT)/health (emulator: http://tileproxy:8088/proxy?url=)"

tileproxy-stop:
	-@$(DOCKER) rm -f tileproxy >/dev/null 2>&1

tileproxy-logs:
	$(DOCKER) logs -f tileproxy

sm64-clean:
	rm -rf games/sm64/sm64ex/build/$(SM64_VERSION)_symbian build/sm64

# ---- c1 (Crash Bandicoot decomp port) ----------------------------------------
# Needs the game's streams/*.nsf|nsd in sources/c1/streams (see sources/c1/streams/README.md).
.PHONY: c1-lib c1
c1-lib: | port-c1
	$(RUN) make -C /work/sources/c1 -f Makefile.symbian -j$(shell nproc)

c1: c1-lib
	$(MAKE) sis APP=c1

# ---- c2c (Crash Bandicoot 2 static recompilation + PCSX core) ---------------
# Needs your own PAL disc image (SCES-00967) in E:\c2c on the phone (sources/c2c/e7/README.md).
.PHONY: c2c-lib c2c c2c-clean
c2c-lib: | port-c2c
	$(CXX_RUN) make -C /work/sources/c2c/e7 -f Makefile.symbian -j$(shell nproc)

c2c: c2c-lib
	$(MAKE) sis APP=c2c IMAGE=nokia-cxx

c2c-clean:
	rm -rf build/c2c-e7

# ---- Quake II (id's GPL source, software renderer) ---------------------------
# Needs baseq2/pak0.pak on the phone (see sources/quake2/README.md); nothing of it is built in.
.PHONY: q2-lib q2 q2-clean
q2-lib: | port-quake2
	$(RUN) make -C /work/sources/quake2 -f Makefile.symbian -j$(shell nproc)

q2: q2-lib
	$(MAKE) sis APP=quake2

q2-clean:
	rm -rf sources/quake2/build-symbian build/quake2

# ---- Quake III Arena (id's GPL source, GLES2 shim renderer) -------------------
# Needs baseq3/pak0.pk3 on the phone (E:\quake3\baseq3, see sources/Quake-III-Arena/README.E7.md).
.PHONY: q3-lib q3 q3-clean
q3-lib: | port-Quake-III-Arena
	$(RUN) make -C /work/sources/Quake-III-Arena -f Makefile.symbian -j$(shell nproc)

q3: q3-lib
	$(MAKE) sis APP=Quake-III-Arena

q3-clean:
	rm -rf sources/Quake-III-Arena/build-symbian build/Quake-III-Arena

# ---- OpenLara (classic fixed-point engine, software rasterizer) --------------
# Needs the pre-packed level data on the phone (see sources/OpenLara/src/platform/e7/README.md).
.PHONY: openlara
openlara: | port-OpenLara
	$(MAKE) sis APP=OpenLara

# ---- hosted C++ (GCC 14 libstdc++ over Open C) -------------------------------
# nokia-cxx = nokia-qt + /opt/symbian/cxx (std::string/containers/threads/format,
# exceptions...). The libultraship ports (PaperBoat, Shipwright, SpaghettiKart)
# build in it. dev/cxxtest is its self-test (results on screen and in
# C:\data\cxxtest.log).
CXX_RUN = $(DOCKER) run --rm -t $(USERFLAG) -e HOME=/tmp -v $(CURDIR):/work nokia-cxx
.PHONY: cxx-image cxxtest
cxx-image:
	$(DOCKER) build -f docker/Dockerfile.cxx -t nokia-cxx .

cxxtest:
	$(CXX_RUN) make -C /work/dev/cxxtest/core -B
	$(MAKE) sis APP=cxxtest IMAGE=nokia-cxx

# ---- SpaghettiKart (Mario Kart 64 PC port, libultraship) ---------------------
# The game + libultraship as one static archive (CMake, nokia-cxx), then the Qt
# app around it. No ROM data goes into the package: make mk64.o2r on a PC from
# your own ROM (sources/SpaghettiKart/e7/README.md) and copy it to the phone.
SK_BUILD = build/spaghettikart-e7
.PHONY: spaghettikart-lib spaghettikart
spaghettikart-lib: | port-SpaghettiKart
	$(CXX_RUN) sh -c 'cmake -S /work/sources/SpaghettiKart/e7 -B /work/$(SK_BUILD) \
	  -DCMAKE_TOOLCHAIN_FILE=/opt/symbian/cxx/symbian-toolchain.cmake -DCMAKE_BUILD_TYPE=Release \
	  && cmake --build /work/$(SK_BUILD) -j$$(nproc)'

spaghettikart: spaghettikart-lib
	$(MAKE) sis APP=SpaghettiKart IMAGE=nokia-cxx

# ---- PaperBoat (Paper Mario 64 PC port, libultraship) -----------------------
# Same layout as SpaghettiKart. No ROM data goes into the package: make
# pm64.o2r on a PC from your own ROM (sources/PaperBoat/e7/README.md).
PB_BUILD = build/paperboat-e7
.PHONY: paperboat-lib paperboat
paperboat-lib: | port-PaperBoat
	$(CXX_RUN) sh -c 'cmake -S /work/sources/PaperBoat/e7 -B /work/$(PB_BUILD) \
	  -DCMAKE_TOOLCHAIN_FILE=/opt/symbian/cxx/symbian-toolchain.cmake -DCMAKE_BUILD_TYPE=Release \
	  && cmake --build /work/$(PB_BUILD) -j$$(nproc)'

paperboat: paperboat-lib
	$(MAKE) sis APP=PaperBoat IMAGE=nokia-cxx

# ---- GoldenEye 007 (n64decomp/007 PC port, own fast3d) -----------------------
# The game + port layer as one static archive (CMake, nokia-cxx), then the Qt
# app around it. No ROM data goes into the package: copy your own .z64 to the
# phone (sources/goldeneye-pc-port/e7/README.md).
GE_BUILD = build/ge007-e7
GE_ROMID ?= ntsc-final
.PHONY: goldeneye-lib goldeneye
goldeneye-lib: | port-goldeneye-pc-port
	$(CXX_RUN) sh -c 'cmake -S /work/sources/goldeneye-pc-port/e7 -B /work/$(GE_BUILD) \
	  -DCMAKE_TOOLCHAIN_FILE=/work/sources/goldeneye-pc-port/e7/toolchain-e7.cmake -DCMAKE_BUILD_TYPE=Release \
	  -DROMID=$(GE_ROMID) && cmake --build /work/$(GE_BUILD) -j$$(nproc) $(GE_MAKEFLAGS)'

# build-app.sh copies <folder>.sis; this package is named after its TARGET
goldeneye: goldeneye-lib
	rm -f build/goldeneye-pc-port/GoldenEye.sis
	$(MAKE) sis APP=goldeneye-pc-port IMAGE=nokia-cxx || test -f build/goldeneye-pc-port/GoldenEye.sis
	cp build/goldeneye-pc-port/GoldenEye.sis out/GoldenEye.sis
	@echo "==> out/GoldenEye.sis"

# ---- Need For Speed II SE (zaps166/NFSIISE: C++ translation of the PC game) ----
# The game's own C++ translation is the src/Cpp submodule. No game data goes into the package: copy your own gamedata/ and fedata/ to
# E:\nfs2se on the phone (sources/NFSIISE/README.E7.md).
.PHONY: nfs2se-lib nfs2se nfs2se-clean
nfs2se-lib: | port-NFSIISE
	$(CXX_RUN) make -C /work/sources/NFSIISE/e7 -f Makefile.symbian -j$(shell nproc)

nfs2se: nfs2se-lib
	$(MAKE) sis APP=NFSIISE IMAGE=nokia-cxx

nfs2se-clean:
	rm -rf build/nfs2se-e7 build/NFSIISE

# ---- Half-Life (Xash3D FWGS + hlsdk-portable) ----
# Engine, game and client code are linked statically into one archive. No
# Valve data goes into the package: copy your own valve/ folder to
# E:\halflife (games/halflife/e7/README.md).
HL_BUILD = build/halflife-e7
.PHONY: halflife-lib halflife
halflife-lib: | port-halflife
	$(CXX_RUN) sh -c 'make -C /work/games/halflife/e7 -f Makefile.symbian -j$$(nproc) all'

halflife: halflife-lib
	$(MAKE) sis APP=halflife IMAGE=nokia-cxx

# ---- Bounce Boing Touch Voyage (original N-Gage program, native) --------------
# games/bounce/original and data come from your own copy of the game.
.PHONY: bounce-lib bounce
bounce-lib:
	$(CXX_RUN) sh -c 'make -f /work/games/bounce/Makefile.symbian -j$$(nproc) all'

bounce: bounce-lib
	rm -f build/bounce/main.o    # it holds the version from bounce.pro
	$(MAKE) sis APP=bounce IMAGE=nokia-cxx

# the same with the endless level; installs beside it
.PHONY: bounce-endless-lib bounce-endless
bounce-endless-lib:
	$(CXX_RUN) sh -c 'make -f /work/games/bounce-endless/Makefile.symbian -j$$(nproc) all'

bounce-endless: bounce-endless-lib
	touch games/bounce-endless/qt/main.cpp    # it holds the version from bounce.pro
	$(MAKE) sis APP=bounce-endless IMAGE=nokia-cxx || test build/bounce-endless/bounceendless.sis -nt games/bounce-endless/qt/main.cpp
	cp build/bounce-endless/bounceendless.sis out/bounce-endless.sis

# ---- Shipwright (Ship of Harkinian, Ocarina of Time PC port, libultraship) ----
# Same layout as PaperBoat. No ROM data goes into the package: make oot.o2r on
# a PC from your own ROM (sources/Shipwright/e7/README.md). soh.o2r holds only the
# port's own assets; the host (x86) tools in nokia-skprof build it.
SW_BUILD = build/shipwright-e7
.PHONY: shipwright-o2r shipwright-lib shipwright
shipwright-o2r: | port-Shipwright
	$(DOCKER) run --rm -t $(USERFLAG) -e HOME=/tmp -v $(CURDIR):/work nokia-skprof \
	  sh /work/sources/Shipwright/e7/host-tools.sh

shipwright-lib: | port-Shipwright
	$(CXX_RUN) sh -c 'cmake -S /work/sources/Shipwright/e7 -B /work/$(SW_BUILD) \
	  -DCMAKE_TOOLCHAIN_FILE=/opt/symbian/cxx/symbian-toolchain.cmake -DCMAKE_BUILD_TYPE=Release \
	  && cmake --build /work/$(SW_BUILD) -j$$(nproc)'

shipwright: shipwright-o2r shipwright-lib
	$(MAKE) sis APP=Shipwright IMAGE=nokia-cxx

# ---- Moonlight (GameStream/Sunshine client, DevVideo hardware H.264) ----------
.PHONY: moonlight-lib moonlight moonlight-clean
moonlight-lib: | port-moonlight
	$(RUN) make -k -C /work/apps/moonlight -f Makefile.symbian -j$(shell nproc)

moonlight: moonlight-lib
	$(MAKE) sis APP=moonlight

moonlight-clean:
	rm -rf apps/moonlight/build-symbian build/moonlight

# ---- E7 Torrent (BitTorrent client, mbedTLS for TLS 1.3 HTTPS trackers) -------
# torrent-cli: the headless engine test tool for the desktop (apps/torrent/tests).
.PHONY: radio-lib
radio-lib: | port-radio
	$(RUN) make -C /work/apps/radio -f Makefile.symbian -j$(shell nproc)

.PHONY: torrent-lib torrent torrent-cli torrent-clean
torrent-lib: | port-torrent
	$(RUN) make -C /work/apps/torrent -f Makefile.symbian -j$(shell nproc)

torrent: torrent-lib
	$(MAKE) sis APP=torrent

torrent-cli: | port-torrent
	mkdir -p build-sim/torrentcli
	$(DOCKER) run --rm -e HOME=/tmp -v $(CURDIR):/work -w /work/build-sim/torrentcli nokia-sim \
	  sh -c 'qmake /work/apps/torrent/tests/torrentcli.pro QMAKE_CXXFLAGS+=-D_GLIBCXX_USE_CXX11_ABI=0 && make -j$$(nproc)'

torrent-clean:
	rm -rf apps/torrent/build-symbian build/torrent build-sim/torrent build-sim/torrentcli

# ---- SMB Vanilla (Super Mario Bros / Lost Levels decompilation) ---------------
# Needs your own smb.nes (or smb2j.fds) on the phone (see sources/SMB-Vanilla/src/platform/e7/README.md).
.PHONY: smb-lib smb smb-clean
smb-lib: | port-smb
	$(CXX_RUN) make -C /work/sources/SMB-Vanilla/src/platform/e7 -f Makefile.symbian -j$(shell nproc)

smb: smb-lib
	$(MAKE) sis APP=smb IMAGE=nokia-cxx

smb-clean:
	rm -rf build/smb-e7 build/smb

# ---- Disney's Tarzan (N64, recompiled) ---------------------------------------
# tarzan-gen turns your own ROM into C with the symbol list of the public decomp:
#   make tarzan-gen TARZAN_ROM=/path/tarzan.z64 TARZAN_SYMS=/path/tarzan-n64-decomp/build.json
# Keep the result (build/tarzan/gen) and the .sis to yourself, like the ROM.
.PHONY: tarzan-gen tarzan-lib tarzan
tarzan-gen:
	python3 games/tarzan/tools/recomp.py "$(TARZAN_ROM)" "$(TARZAN_SYMS)" build/tarzan/gen

tarzan-lib:
	@test -f build/tarzan/gen/rc_table.c || { echo "run make tarzan-gen first (see games/tarzan/README.md)"; exit 1; }
	$(CXX_RUN) sh -c 'make -f /work/games/tarzan/Makefile.symbian -j$$(nproc) all'

tarzan: tarzan-lib
	rm -f build/tarzan/main.o    # it holds the version from tarzan.pro
	$(MAKE) sis APP=tarzan IMAGE=nokia-cxx
