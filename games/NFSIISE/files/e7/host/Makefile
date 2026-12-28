# Reference build of the same C++ translation for a 32-bit x86 Linux desktop (GLES2 renderer,
# like the phone). Used to check that optimizations of src/Cpp/NFS2SE.cpp keep the game working
# and to profile it at full speed. Runs in the nfs2-host32 container (see e7/host/Dockerfile).
#   make -C e7/host [OUT=...] [PASSES=...]   -> build/nfs2se-host/nfs2se
SRC  := ../../src
OUT  := ../../../../build/nfs2se-host
# the translation as rewritten by e7/opt/optimize.py (PASSES=a,b limits it to those passes)
CPPSRC := $(OUT)/NFS2SE_e7.cpp
PASSES ?=
OPT  ?= -O2 -DNDEBUG -fno-strict-aliasing -fwrapv -g
CXX  ?= g++
CC   ?= gcc

CFILES := DInput EAcsnd FetchTrackRecords Glide2x Kernel32 Timer User32 WinMM Wrapper Wsock32
COBJS  := $(CFILES:%=$(OUT)/%.o) $(OUT)/host_idle.o

all: $(OUT)/nfs2se

$(OUT)/%.o: $(SRC)/%.c
	@mkdir -p $(OUT)
	$(CC) -m32 -c -std=gnu89 $(OPT) -w -DNFS_CPP -DGLES2 -DGLIDE_BATCHING $< -o $@

$(OUT)/host_idle.o: host_idle.c
	@mkdir -p $(OUT)
	$(CC) -m32 -c $(OPT) $< -o $@

$(CPPSRC): $(SRC)/Cpp/NFS2SE.cpp ../opt/optimize.py FORCE
	@mkdir -p $(OUT)
	python3 ../opt/optimize.py $< $@.tmp $(if $(PASSES),--only $(PASSES))
	@if cmp -s $@.tmp $@; then rm $@.tmp; else mv $@.tmp $@; fi

FORCE:

$(OUT)/NFS2SE.o: $(CPPSRC)
	@mkdir -p $(OUT)
	$(CXX) -m32 -c -std=gnu++14 $(OPT) -fno-rtti -fno-exceptions -Wno-narrowing -w $< -o $@

$(OUT)/nfs2se: $(COBJS) $(OUT)/NFS2SE.o
	$(CXX) -m32 -o $@ $^ -lSDL2 -lGLESv2 -lm -lpthread

.PHONY: all clean FORCE
clean:
	rm -rf $(OUT)

# Glide2x.c #includes its renderer (and both use the headers)
$(OUT)/Glide2x.o: $(wildcard $(SRC)/Glide2x/*.c) $(wildcard $(SRC)/*.h)
