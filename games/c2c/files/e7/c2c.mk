# Source lists and per-group flags for the c2c static port, shared by
# e7/host/Makefile (host gcc test build) and e7/Makefile.symbian.
# Expects C2C_ROOT (sources/c2c) and ZZ_DIR (generated split code).

C2C_GAME_C   := $(filter-out %/main.c %/zz.c,$(wildcard $(C2C_ROOT)/src/*.c))
C2C_GAME_CXX := $(wildcard $(C2C_ROOT)/src/*.cc)
C2C_EMU_C    := $(wildcard $(C2C_ROOT)/srcemu/*.c)
C2C_PORT_C   := $(C2C_ROOT)/e7/port/c2c_core.c $(C2C_ROOT)/e7/port/c2c_plugins.c

RA := $(C2C_ROOT)/e7/ext/rearmed
C2C_GPU_C    := $(RA)/plugins/gpulib/gpu.c $(RA)/plugins/gpulib/vout_pl.c $(RA)/plugins/gpulib/prim.c \
                $(C2C_ROOT)/e7/port/c2c_hwgpu.c
C2C_GPU_CXX  := $(RA)/plugins/gpu_unai/gpulib_if.cpp $(RA)/plugins/gpu_unai/old/if.cpp
C2C_SPU_C    := $(RA)/plugins/dfsound/spu.c $(RA)/plugins/dfsound/dma.c \
                $(RA)/plugins/dfsound/registers.c $(RA)/plugins/dfsound/freeze.c \
                $(RA)/plugins/dfsound/out.c

C2C_DEFS := -DC2C_STATIC -DC2C_NO_SDL
C2C_HDRS := $(wildcard $(C2C_ROOT)/src/*.h $(C2C_ROOT)/src/*.hh $(C2C_ROOT)/e7/port/*.h)

# game code + generated code: src/ headers, port glue
C2C_GAME_FLAGS := $(C2C_DEFS) -I$(C2C_ROOT)/src -I$(C2C_ROOT)/e7/port -fno-strict-aliasing
# PCSX core: its own headers only via "" (it ships a stdint.h)
C2C_EMU_FLAGS := $(C2C_DEFS) -iquote $(C2C_ROOT)/srcemu -I$(C2C_ROOT)/e7/port/compat -I$(C2C_ROOT)/e7/port \
                 -DPCSXRCORE -D__LINUX__ -DNOPSXREC -Dstrnicmp=strncasecmp -fno-strict-aliasing -Wno-implicit-function-declaration -Wno-int-conversion \
                 -Wno-incompatible-pointer-types
C2C_RA_FLAGS := -I$(RA)/include -I$(RA) -DREARMED -DUSE_GPULIB=1 -DHAVE_C2C
# gpu_unai's gpulib entry points get an unai_ prefix: e7/port/c2c_hwgpu.c
# provides the real ones and switches between gpu_unai and the GLES2 renderer
C2C_UNAI_RENAME := $(foreach f,init finish notify_screen_change do_cmd_list sync_ecmds \
                     update_caches flush_queues set_interlace set_config,-Drenderer_$(f)=unai_renderer_$(f))
C2C_PORT_FLAGS := $(C2C_DEFS) -iquote $(C2C_ROOT)/srcemu -I$(C2C_ROOT)/e7/port/compat -I$(C2C_ROOT)/e7/port -I$(RA)

# ARM-only assembly (gpu_unai sprite/poly inner loops, dfsound mixer)
C2C_ARM_S := $(RA)/plugins/gpu_unai/gpu_arm.S $(RA)/plugins/dfsound/arm_utils.S
