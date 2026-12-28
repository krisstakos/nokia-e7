# Builds libcxxcore.a with the hosted libstdc++ (nokia-cxx image, docker/Dockerfile.cxx).
ROOT  := $(abspath $(dir $(lastword $(MAKEFILE_LIST))))
include /opt/symbian/cxx/symbian-cxx.mk

OUT := $(ROOT)/../build
$(OUT)/libcxxcore.a: $(ROOT)/core.cpp
	@mkdir -p $(OUT)
	$(SYM_CXX) $(SYM_CXXFLAGS) -std=gnu++20 -O2 -c $< -o $(OUT)/core.o
	$(SYM_AR) rcs $@ $(OUT)/core.o
