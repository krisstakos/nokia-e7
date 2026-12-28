# Compiler setup for C/C++ code built against the hosted GCC 14 libstdc++ on
# Symbian^3 (Open C underneath). Include from a Makefile run inside nokia-cxx:
#   include /opt/symbian/cxx/symbian-cxx.mk
# then compile with $(SYM_CC) / $(SYM_CXX) (the sym-gcc/sym-g++ drivers add
# the Symbian arch flags, defines and include order themselves), archive with
# $(SYM_AR), and link the Qt app with
#   LIBS += -L/opt/symbian/cxx/lib libsymcxx.a libgcc.a
# SYM_CFLAGS/SYM_CXXFLAGS are kept (empty) for Makefiles that still pass them.

CXXR    ?= $(patsubst %/,%,$(dir $(lastword $(MAKEFILE_LIST))))
SYM_GCC ?= /opt/symbian/gcc
SYM_EPOC ?= /opt/symbian/sdk/epoc32
SYM_CC  := $(CXXR)/bin/sym-gcc
SYM_CXX := $(CXXR)/bin/sym-g++
SYM_AR  := $(SYM_GCC)/bin/arm-none-symbianelf-ar

SYM_CFLAGS   :=
SYM_CXXFLAGS :=
