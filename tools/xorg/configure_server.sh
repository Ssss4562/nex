#!/bin/bash
P=/home/claude/xorg/sysroot
cd /home/claude/xorg/src/xorg-server-1.19.6
export CC=/opt/musl32/bin/musl-gcc
export CFLAGS="-Os -fno-pie -idirafter /opt/musl32/kinc -I$P/include"
export CPPFLAGS="-I$P/include"
export LDFLAGS="-static -no-pie -L$P/lib -Wl,-Ttext-segment=0x40000000 -Wl,-z,norelro"
export PKG_CONFIG_LIBDIR=$P/lib/pkgconfig:$P/share/pkgconfig PKG_CONFIG_PATH=
export LIBS="-lm"
./configure --prefix=/usr --host=i386-linux-musl --enable-static --disable-shared \
 --disable-xorg --disable-xvfb --disable-xnest --disable-xwin --disable-dmx --disable-xephyr --enable-kdrive --enable-xfbdev \
 --disable-kdrive-kbd --disable-kdrive-mouse --disable-kdrive-evdev --disable-tslib \
 --disable-glx --disable-dri --disable-dri2 --disable-dri3 --disable-present --disable-glamor --disable-aiglx --disable-xv --disable-xvmc \
 --disable-dga --disable-screensaver --disable-xdmcp --disable-xdm-auth-1 --disable-xres --disable-xinerama --disable-composite --disable-mitshm \
 --disable-config-hal --disable-config-udev --disable-config-udev-kms --disable-libunwind --disable-unit-tests --disable-docs --disable-devel-docs \
 --disable-secure-rpc --disable-xshmfence --disable-dpms --disable-xf86bigfont --disable-xace --disable-xselinux --disable-xcsecurity --disable-record \
 --disable-ipv6 --disable-input-thread --disable-xcmisc --disable-pciaccess --without-dtrace --with-sha1=libmd \
 --with-xkb-path=/usr/share/X11/xkb --with-xkb-bin-directory=/usr/bin --with-xkb-output=/tmp \
 --with-default-font-path=built-ins --with-fontrootdir=/usr/share/fonts/X11 --with-log-dir=/tmp --disable-dependency-tracking
echo CONF-EXIT=$?
