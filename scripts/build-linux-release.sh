#!/bin/sh
# The Linux release build, run in an almalinux:9 container (glibc 2.34) so the
# player runs on every distribution with glibc 2.34 or newer. GCC 13 from
# gcc-toolset (libnode.a is built with GCC 13), its libstdc++ and libgcc
# linked statically (WASMCART_STATIC_RUNTIME), SDL2 static from source
# (scripts/build-sdl2-static.sh). scripts/check-portable.mjs checks the result.
#
# The CI runs it from the repo root, with deps/libnode and deps/wgpu fetched:
#   docker run --rm -v "$PWD:$PWD" -w "$PWD" almalinux:9 \
#     sh scripts/build-linux-release.sh "$(id -u):$(id -g)"
# It leaves build/ owned by the given user, so later steps can strip it.
set -eu
OWNER=${1:-}

dnf -y -q install dnf-plugins-core epel-release
dnf config-manager --set-enabled crb
dnf -y -q install gcc-toolset-13-gcc-c++ cmake make tar gzip \
  libX11-devel libXext-devel libXcursor-devel libXi-devel libXfixes-devel \
  libXrandr-devel libXScrnSaver-devel wayland-devel wayland-protocols-devel \
  libxkbcommon-devel libdecor-devel alsa-lib-devel pulseaudio-libs-devel \
  pipewire-devel libsamplerate-devel libdrm-devel mesa-libgbm-devel \
  libglvnd-devel systemd-devel dbus-devel vulkan-headers vulkan-loader-devel
. /opt/rh/gcc-toolset-13/enable

sh scripts/build-sdl2-static.sh /opt/sdl2 deps/sdl2-src
mkdir -p build
cmake -S . -B build \
  -DSDL2_STATIC_PREFIX=/opt/sdl2 -DWASMCART_STATIC_RUNTIME=ON \
  -DWASMCART_WGPU_JS_DIR="$PWD/deps/wgpu/wasmcart/src/wgpu" \
  -DNATIVE_DAWN_DIR="$PWD/deps/wgpu/native-dawn"
cmake --build build --parallel "$(nproc)"
rm -rf deps/sdl2-src
if [ -n "$OWNER" ]; then chown -R "$OWNER" build deps; fi
