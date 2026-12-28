# syntax=docker/dockerfile:1.7
#
# Qt 4.7.4 for Symbian^3 / Anna / Belle (Nokia E7) on Linux.
#
#   docker build -f docker/Dockerfile -t nokia-qt .      (from the repo root)
#
# Needs in ./vendor (downloaded by `make vendor`, never baked into git):
#   Symbian_3_SDK_v1_0_en.zip          Symbian^3 SDK 1.0           (archive.org)
#   QtSdk-offline-win-x86-v1.2.1.exe   Qt SDK 1.2.1, used only for its
#                                      prebuilt Qt-for-Symbian target (archive.org)
#
# Stages:
#   base   Ubuntu 16.04 (GnuPoc's tools build there unmodified) + 32-bit libs
#   gcce   modern GCC for arm-none-symbianelf, built from source (~30 min, cached)
#   tools  GnuPoc native EKA2 tools (elf2e32, rcomp, makesis, signsis, ...)
#   sdk    Symbian^3 SDK unpacked + patched for Linux/modern GCC/Perl
#   qt     Qt-for-Symbian binaries (from the Qt SDK) merged into the SDK,
#          native qmake/moc/uic/rcc built from the Qt 4.7.4 source
#   final  everything above, nothing else

ARG GNUPOC_COMMIT=d3ddaf58c734ad3ab34dc60a012f9d4768a9ed3e
# Helper scripts from github.com/RuhanSA079/SymbianApps (pinned + checksummed).
ARG SYMAPPS_COMMIT=54b7b05e9f8beb17bec84f60860ff97d35e63689

# ---------------------------------------------------------------------------
FROM ubuntu:16.04 AS base
ENV DEBIAN_FRONTEND=noninteractive
RUN dpkg --add-architecture i386 && apt-get update && apt-get install -y --no-install-recommends \
        build-essential g++ make patch perl python python3 unzip zip bzip2 xz-utils \
        p7zip-full flex bison zlib1g-dev libssl-dev openssl ca-certificates wget git file \
        libc6:i386 libstdc++6:i386 zlib1g:i386 m4 \
    && rm -rf /var/lib/apt/lists/*

# ---------------------------------------------------------------------------
FROM base AS gcce
ARG SYMAPPS_COMMIT
RUN wget -q -O /tmp/build-gcce.sh \
        https://raw.githubusercontent.com/RuhanSA079/SymbianApps/${SYMAPPS_COMMIT}/env/build-gcce.sh \
    && echo "8fe841e7a9d46f289351fb9310b3b60ba3891a8bd2a6133951e433a520933a92  /tmp/build-gcce.sh" | sha256sum -c - \
    && sh /tmp/build-gcce.sh /opt/symbian/gcc /tmp/gcce-build && rm -rf /tmp/gcce-build /tmp/build-gcce.sh

# ---------------------------------------------------------------------------
FROM base AS tools
ARG GNUPOC_COMMIT
ARG SYMAPPS_COMMIT
WORKDIR /opt/symbian/src
RUN git clone -q https://github.com/mstorsjo/gnupoc-package.git \
    && cd gnupoc-package && git checkout -q ${GNUPOC_COMMIT}
# Patched unshield (needed to unpack the SDK's InstallShield cabinets).
RUN cd gnupoc-package/sdks/unshield \
    && tar -zxf unshield-svn-3953.tar.gz && cd unshield-svn \
    && ./configure --enable-shared=no >/dev/null && make >/dev/null \
    && cp src/unshield ../unshield
# Native EKA2 tools; install_eka2_tools wants a toolchain dir to drop them into.
RUN mkdir -p /opt/symbian/eka2/bin && cd gnupoc-package/tools \
    && ./install_eka2_tools /opt/symbian/eka2
# abld/bldmake wrappers (only needed for non-qmake, classic Symbian projects).
RUN cd gnupoc-package/sdks && ./install_wrapper /opt/symbian/gnupoc \
    && sed -i 's#^EKA2TOOLS=.*#EKA2TOOLS=/opt/symbian/eka2/bin#' /opt/symbian/gnupoc/gnupoc-common.sh \
    && echo 'export PATH="/opt/symbian/gcc/bin:$PATH"' >> /opt/symbian/gnupoc/gnupoc-common.sh
RUN for f in fix-perl.pl:113d0add5eb1a798d96caf871c88ec5143891f54a9bd4009a7254cb7d5e4f26e \
             patch-sdk-gcce.sh:53a71cf9ae676f44b59a4c17aed17cf5e62dd03ca9c60ec22abbb1d8c820a931; do \
        n=${f%%:*}; h=${f##*:}; \
        wget -q -O /opt/symbian/src/$n https://raw.githubusercontent.com/RuhanSA079/SymbianApps/${SYMAPPS_COMMIT}/env/$n \
        && echo "$h  /opt/symbian/src/$n" | sha256sum -c - || exit 1; \
    done

# ---------------------------------------------------------------------------
FROM tools AS sdk
ENV EPOCROOT=/opt/symbian/sdk/
RUN --mount=type=bind,source=vendor,target=/vendor \
    echo "8b34b9bf6baf932d850229ba527d1067  /vendor/Symbian_3_SDK_v1_0_en.zip" | md5sum -c - \
    && cp -r /opt/symbian/src/gnupoc-package/sdks /tmp/sdks && cd /tmp/sdks \
    && ./install_gnupoc_symbian3 /vendor/Symbian_3_SDK_v1_0_en.zip /opt/symbian/sdk \
    && rm -rf /tmp/sdks
# Perl >= 5.22 and GCC >= 4 fixes for the SDK's build scripts.
RUN cd $EPOCROOT/epoc32/tools \
    && grep -rlE 'defined *\(? *[%@]' --include=*.pm --include=*.pl . | xargs -r perl /opt/symbian/src/fix-perl.pl \
    && sh /opt/symbian/src/patch-sdk-gcce.sh

# ---------------------------------------------------------------------------
FROM sdk AS qt
ARG QT_VER=4.7.4
ARG QT_SHA256=97195ebce8a46f9929fb971d9ae58326d011c4d54425389e6e936514f540221e
COPY docker/scripts/ /opt/symbian/scripts/
# 1) Prebuilt Qt-for-Symbian (headers, .dso import libs, qtmain.lib) from the Qt SDK.
RUN --mount=type=bind,source=vendor,target=/vendor \
    echo "ef3c33cb8c5aa3104a83cec592da8cc1  /vendor/QtSdk-offline-win-x86-v1.2.1.exe" | md5sum -c - \
    && sh /opt/symbian/scripts/install-qt-target.sh /vendor/QtSdk-offline-win-x86-v1.2.1.exe
# 2) Native host tools + mkspecs from the matching Qt source release.
RUN wget -q -O /tmp/qt.tar.gz https://download.qt.io/archive/qt/4.7/qt-everywhere-opensource-src-${QT_VER}.tar.gz \
    && echo "${QT_SHA256}  /tmp/qt.tar.gz" | sha256sum -c - \
    && sh /opt/symbian/scripts/install-qt-host.sh /tmp/qt.tar.gz /opt/symbian/qt \
    && rm /tmp/qt.tar.gz
# 3) Makespec tweaks for modern GCC + GnuPoc's elf2e32.
RUN sh /opt/symbian/scripts/patch-qt-gcc.sh

# ---------------------------------------------------------------------------
FROM tools AS final
COPY --from=gcce /opt/symbian/gcc /opt/symbian/gcc
COPY --from=qt   /opt/symbian/sdk /opt/symbian/sdk
COPY --from=qt   /opt/symbian/qt  /opt/symbian/qt
COPY docker/scripts/ /opt/symbian/scripts/
ENV EPOCROOT=/opt/symbian/sdk/ \
    QMAKESPEC=symbian-gcce \
    PATH=/opt/symbian/qt/bin:/opt/symbian/gcc/bin:/opt/symbian/eka2/bin:/opt/symbian/sdk/epoc32/tools:/opt/symbian/gnupoc:$PATH
WORKDIR /work
