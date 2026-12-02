#!/bin/sh
# Rebuilds third_party/fastfetch/fastfetch: the REAL fastfetch (2.48.0), static i386 musl, all optional modules off.
# Source: https://github.com/fastfetch-cli/fastfetch (tag 2.48.0). Needs cmake, /opt/musl32 and /opt/musl32/kinc (see build_nano.sh).
set -e
tar xzf ff.tgz; cd fastfetch-2.48.0; mkdir -p b; cd b
cmake .. -DCMAKE_BUILD_TYPE=MinSizeRel -DCMAKE_C_COMPILER=/opt/musl32/bin/musl-gcc \
  -DCMAKE_EXE_LINKER_FLAGS="-static -no-pie -Wl,-Ttext-segment=0x40000000 -Wl,-z,norelro" \
  -DCMAKE_C_FLAGS="-fno-pie -idirafter /opt/musl32/kinc" -DCMAKE_POSITION_INDEPENDENT_CODE=OFF -DBUILD_FLASHFETCH=OFF \
  -DENABLE_VULKAN=OFF -DENABLE_WAYLAND=OFF -DENABLE_XCB_RANDR=OFF -DENABLE_XRANDR=OFF -DENABLE_DRM=OFF -DENABLE_GIO=OFF -DENABLE_DCONF=OFF \
  -DENABLE_DBUS=OFF -DENABLE_IMAGEMAGICK6=OFF -DENABLE_IMAGEMAGICK7=OFF -DENABLE_CHAFA=OFF -DENABLE_EGL=OFF -DENABLE_GLX=OFF -DENABLE_OPENCL=OFF \
  -DENABLE_FREETYPE=OFF -DENABLE_PULSE=OFF -DENABLE_DDCUTIL=OFF -DENABLE_ELF=OFF -DENABLE_THREADS=ON -DENABLE_LIBZFS=OFF -DENABLE_RPM=OFF \
  -DENABLE_SQLITE3=OFF -DENABLE_ZLIB=OFF -DENABLE_DIRECTX_HEADERS=OFF -DENABLE_SYSTEM_YYJSON=OFF -DBUILD_TESTS=OFF
make -j8 fastfetch && strip -o ../../fastfetch fastfetch
