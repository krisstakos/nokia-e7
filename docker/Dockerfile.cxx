# syntax=docker/dockerfile:1.7
#
# nokia-cxx: the nokia-qt toolchain + a hosted GCC 14.2 libstdc++ (std::string,
# containers, iostreams, exceptions, std::thread, std::format, ...) built over
# Open C, in /opt/symbian/cxx. Needed by the libultraship ports (PaperBoat,
# Shipwright, SpaghettiKart). See docker/cxx/build-libstdcxx.sh.
#
#   docker build -f docker/Dockerfile.cxx -t nokia-cxx .     (needs nokia-qt)
#
FROM nokia-qt AS base
# CMake for the libultraship-based ports (they need >= 3.26; Ubuntu 16.04 has none)
ARG CMAKE_VER=3.31.6
ARG CMAKE_SHA256=5a1133ff103c71eb5120e2cc3de922733e7d8a26a98ae716397e8676adb367bf
RUN wget -q -O /tmp/cmake.tar.gz https://github.com/Kitware/CMake/releases/download/v${CMAKE_VER}/cmake-${CMAKE_VER}-linux-x86_64.tar.gz \
    && echo "${CMAKE_SHA256}  /tmp/cmake.tar.gz" | sha256sum -c - \
    && mkdir -p /opt/cmake && tar xzf /tmp/cmake.tar.gz -C /opt/cmake --strip-components=1 \
    && rm /tmp/cmake.tar.gz && ln -s /opt/cmake/bin/cmake /usr/local/bin/cmake

FROM base AS build
ARG GCC_VER=14.2.0
ARG GCC_SHA256=a7b39bc69cbf9e25826c5a60ab26477001f7c08d85cec04bc0e29cabed6f3cc9
RUN wget -q -O /tmp/gcc.tar.xz https://ftp.gnu.org/gnu/gcc/gcc-${GCC_VER}/gcc-${GCC_VER}.tar.xz \
    && echo "${GCC_SHA256}  /tmp/gcc.tar.xz" | sha256sum -c - \
    && mkdir -p /src && tar xJf /tmp/gcc.tar.xz -C /src && rm /tmp/gcc.tar.xz
COPY docker/cxx/build-libstdcxx.sh docker/cxx/symcxx_rt.c docker/cxx/symcxx_extra.c docker/cxx/elf-readonly-section.py docker/cxx/symbian_cxx_prefix.h /src/cxx/
RUN bash /src/cxx/build-libstdcxx.sh /src/gcc-${GCC_VER} /opt/symbian/cxx
# libultraship's system dependencies (libzip, nlohmann_json, tinyxml2, spdlog, SDL2)
# compiler drivers + build-system glue (sym-gcc/sym-g++, make fragment, CMake toolchain)
COPY docker/cxx/sym-cc /opt/symbian/cxx/bin/sym-gcc
COPY docker/cxx/symbian-cxx.mk docker/cxx/symbian-toolchain.cmake /opt/symbian/cxx/
COPY docker/cxx/symbian_gles2.h /opt/symbian/cxx/include/
RUN chmod +x /opt/symbian/cxx/bin/sym-gcc && ln -s sym-gcc /opt/symbian/cxx/bin/sym-g++
COPY docker/cxx/build-deps.sh docker/cxx/patch-sdl2.sh /src/cxx/
RUN bash /src/cxx/build-deps.sh /opt/symbian/cxx

FROM base
COPY --from=build /opt/symbian/cxx /opt/symbian/cxx
