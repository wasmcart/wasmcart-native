#!/bin/sh
# Build SDL2 from its release source as a static library, for the Linux and
# macOS releases (CMakeLists.txt: SDL2_STATIC_PREFIX).
#
# Linux: SDL's defaults open X11, Wayland, libdecor, ALSA, PulseAudio,
# PipeWire, KMSDRM, libsamplerate and udev with dlopen at run time, so the
# player needs none of them to start and uses whichever the machine has. A
# distribution's libSDL2.a (Ubuntu's) is built with them as link dependencies
# instead, and then the player would not start without every one installed.
# macOS: system frameworks only, nothing from Homebrew.
#
# usage: sh scripts/build-sdl2-static.sh <install prefix> [work dir]
set -eu
SDL2_VERSION=2.32.10
SDL2_SHA256=5f5993c530f084535c65a6879e9b26ad441169b3e25d789d83287040a9ca5165
PREFIX=$1
WORK=${2:-deps/sdl2-src}

mkdir -p "$WORK"
TARBALL="$WORK/SDL2-$SDL2_VERSION.tar.gz"
curl -sfL "https://github.com/libsdl-org/SDL/releases/download/release-$SDL2_VERSION/SDL2-$SDL2_VERSION.tar.gz" -o "$TARBALL"
if command -v sha256sum >/dev/null 2>&1; then
  GOT=$(sha256sum "$TARBALL" | cut -d' ' -f1)
else
  GOT=$(shasum -a 256 "$TARBALL" | cut -d' ' -f1)
fi
if [ "$GOT" != "$SDL2_SHA256" ]; then
  echo "SDL2-$SDL2_VERSION.tar.gz: sha256 $GOT, expected $SDL2_SHA256" >&2
  exit 1
fi
tar xzf "$TARBALL" -C "$WORK"
cmake -S "$WORK/SDL2-$SDL2_VERSION" -B "$WORK/build" \
  -DCMAKE_BUILD_TYPE=Release \
  -DCMAKE_INSTALL_PREFIX="$PREFIX" -DCMAKE_INSTALL_LIBDIR=lib \
  -DCMAKE_POSITION_INDEPENDENT_CODE=ON \
  -DSDL_SHARED=OFF -DSDL_STATIC=ON -DSDL_TEST=OFF \
  -DSDL_DEPS_SHARED=ON
cmake --build "$WORK/build" --parallel "$( (nproc || sysctl -n hw.ncpu) 2>/dev/null)"
cmake --install "$WORK/build"
