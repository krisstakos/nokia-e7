# Headless host build of the c2c static port (run inside the nokia-skprof
# image: gcc + python3). Usage: make -C e7/host -j$(nproc)
#   M32=1   build a 32-bit binary (closer to the ARM target; needs multilib)
#   ARM=1   cross-build for qemu-arm profiling (arm-linux-gnueabi-gcc, the
#           phone's code generation + the gpu_unai/dfsound assembly)
#   PROF=1  e7prof_mark_* markers for the qemu plugin (e7/prof/run.sh)

C2C_ROOT := $(abspath ../..)
B ?= build
# the generated code is the same for every variant
ZZ_DIR ?= build/zz

ifeq ($(ARM),1)
CROSS ?= arm-linux-gnueabi-
ARCHFLAGS := -march=armv6k -marm -mfpu=vfp -mfloat-abi=softfp -fsigned-char
LDARCH := -static
B := build-arm
else ifeq ($(M32),1)
ARCHFLAGS := -m32
endif
CC := $(CROSS)gcc
CXX := $(CROSS)g++

OPT ?= -O2 -g
# C2C_HOST_TRACE: C2C_TRACE=frame writes a dispatcher trace (src/emu.c)
CFLAGS := $(OPT) $(ARCHFLAGS) -w -DC2C_HOST_TRACE
CXXFLAGS := $(OPT) $(ARCHFLAGS) -w -std=gnu++11
ifeq ($(PROF),1)
CFLAGS += -DC2C_PROF
CXXFLAGS += -DC2C_PROF
B := $(B)-prof
endif

include $(C2C_ROOT)/e7/c2c.mk

ZZ_SRC = $(wildcard $(ZZ_DIR)/*.c)

obj = $(B)/obj/$(1)/$(notdir $(basename $(2))).o
GROUPS := game:$(C2C_GAME_C) gamex:$(C2C_GAME_CXX) emu:$(C2C_EMU_C) gpu:$(C2C_GPU_C) gpux:$(C2C_GPU_CXX) spu:$(C2C_SPU_C) port:$(C2C_PORT_C)

GAME_O  := $(foreach f,$(C2C_GAME_C),$(call obj,game,$(f)))
GAMEX_O := $(foreach f,$(C2C_GAME_CXX),$(call obj,gamex,$(f)))
EMU_O   := $(foreach f,$(C2C_EMU_C),$(call obj,emu,$(f)))
GPU_O   := $(foreach f,$(C2C_GPU_C),$(call obj,gpu,$(f)))
GPUX_O  := $(call obj,gpux,$(RA)/plugins/gpu_unai/gpulib_if.cpp) $(B)/obj/gpux/old_if.o
SPU_O   := $(foreach f,$(C2C_SPU_C),$(call obj,spu,$(f)))
PORT_O  := $(foreach f,$(C2C_PORT_C),$(call obj,port,$(f))) $(B)/obj/port/host_main.o
ifeq ($(ARM),1)
ASM_SRC := $(C2C_ARM_S)
endif
ASM_O   := $(foreach f,$(ASM_SRC),$(call obj,asm,$(f)))
# x86: the GLES2 renderer through Mesa's surfaceless EGL (C2C_HW=1|2)
ifneq ($(ARM),1)
HOSTGL_O := $(B)/obj/port/c2c_hwgl.o $(B)/obj/port/host_gl.o
HOSTGL_LIBS := -lEGL -lGLESv2
CFLAGS += -DC2C_HOST_GL
endif

all: $(B)/c2c-host

$(ZZ_DIR)/.stamp: $(C2C_ROOT)/e7/tools/zzsplit.py $(wildcard $(C2C_ROOT)/srczz/*.h)
	python3 $(C2C_ROOT)/e7/tools/zzsplit.py $(C2C_ROOT)/srczz $(ZZ_DIR)
	touch $@

# second stage so the zz wildcard sees the generated files
$(B)/c2c-host: $(ZZ_DIR)/.stamp $(GAME_O) $(GAMEX_O) $(EMU_O) $(GPU_O) $(GPUX_O) $(SPU_O) $(PORT_O) $(ASM_O) $(HOSTGL_O)
	$(MAKE) -f Makefile zzobjs B=$(B) ZZ_DIR=$(ZZ_DIR)
	$(CXX) $(ARCHFLAGS) $(LDARCH) -o $@ $(GAME_O) $(GAMEX_O) $(EMU_O) $(GPU_O) $(GPUX_O) $(SPU_O) $(PORT_O) $(ASM_O) $(HOSTGL_O) $(B)/obj/zz/*.o $(HOSTGL_LIBS) -lm -lpthread

ZZ_O = $(patsubst $(ZZ_DIR)/%.c,$(B)/obj/zz/%.o,$(ZZ_SRC))
zzobjs: $(ZZ_O)
$(B)/obj/zz/%.o: $(ZZ_DIR)/%.c $(C2C_HDRS)
	@mkdir -p $(dir $@)
	$(CC) $(CFLAGS) $(C2C_GAME_FLAGS) -c $< -o $@

# game code includes src/*.h and the port headers: rebuild on any change
$(GAME_O) $(GAMEX_O) $(PORT_O): $(C2C_HDRS)

define rule
$(call obj,$(1),$(2)): $(2)
	@mkdir -p $$(dir $$@)
	$(3) -c $$< -o $$@
endef
$(foreach f,$(C2C_GAME_C),$(eval $(call rule,game,$(f),$$(CC) $$(CFLAGS) $$(C2C_GAME_FLAGS))))
$(foreach f,$(C2C_GAME_CXX),$(eval $(call rule,gamex,$(f),$$(CXX) $$(CXXFLAGS) $$(C2C_GAME_FLAGS))))
$(foreach f,$(C2C_EMU_C),$(eval $(call rule,emu,$(f),$$(CC) $$(CFLAGS) $$(C2C_EMU_FLAGS))))
$(foreach f,$(C2C_GPU_C),$(eval $(call rule,gpu,$(f),$$(CC) $$(CFLAGS) $$(C2C_RA_FLAGS))))
$(foreach f,$(C2C_SPU_C),$(eval $(call rule,spu,$(f),$$(CC) $$(CFLAGS) $$(C2C_RA_FLAGS))))
$(foreach f,$(C2C_PORT_C),$(eval $(call rule,port,$(f),$$(CC) $$(CFLAGS) $$(C2C_PORT_FLAGS))))
$(eval $(call rule,gpux,$(RA)/plugins/gpu_unai/gpulib_if.cpp,$$(CXX) $$(CXXFLAGS) $$(C2C_RA_FLAGS) $$(C2C_UNAI_RENAME)))
$(foreach f,$(ASM_SRC),$(eval $(call rule,asm,$(f),$$(CC) $$(ARCHFLAGS) $$(C2C_RA_FLAGS))))
$(B)/obj/gpux/old_if.o: $(RA)/plugins/gpu_unai/old/if.cpp
	@mkdir -p $(dir $@)
	$(CXX) $(CXXFLAGS) $(C2C_RA_FLAGS) -c $< -o $@
$(B)/obj/port/c2c_hwgl.o: $(C2C_ROOT)/e7/qt/c2c_hwgl.cpp $(C2C_ROOT)/e7/qt/c2c_hwgl.h $(C2C_ROOT)/e7/port/c2c_hwgpu.h
	@mkdir -p $(dir $@)
	$(CXX) $(CXXFLAGS) -I$(C2C_ROOT)/e7/port -c $< -o $@
$(B)/obj/port/host_gl.o: host_gl.cpp $(C2C_ROOT)/e7/qt/c2c_hwgl.h
	@mkdir -p $(dir $@)
	$(CXX) $(CXXFLAGS) -I$(C2C_ROOT)/e7/qt -c $< -o $@
$(B)/obj/port/host_main.o: host_main.c $(C2C_ROOT)/e7/port/c2c_port.h
	@mkdir -p $(dir $@)
	$(CC) $(CFLAGS) -I$(C2C_ROOT)/e7/port -c $< -o $@

clean:
	rm -rf $(B)

.PHONY: all clean zzobjs
