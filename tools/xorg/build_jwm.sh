#!/bin/sh
# JWM 2.4.3 static for Nex (needs the X client libraries from build_xclients.sh in sysroot). Source: apt-get source -d jwm (jwm_2.4.3.orig.tar.gz)
set -e
P=${P:-$HOME/xorg/sysroot}
tar xzf jwm_2.4.3.orig.tar.gz && mv jwm-* jwm 2>/dev/null || true; cd jwm
autoreconf -fi || true     # needs autopoint + gettext
export CC=/opt/musl32/bin/musl-gcc CFLAGS="-Os -fno-pie -w -idirafter /opt/musl32/kinc -I$P/include" CPPFLAGS="-I$P/include"
export LDFLAGS="-static -no-pie -L$P/lib -Wl,-Ttext-segment=0x40000000 -Wl,-z,norelro" PKG_CONFIG="pkg-config --static" PKG_CONFIG_LIBDIR=$P/lib/pkgconfig LIBS="-lxcb -lXau -lXdmcp"
./configure --prefix=/usr --sysconfdir=/etc --host=i386-linux-musl --disable-png --disable-cairo --disable-rsvg --disable-jpeg --disable-xft --disable-xrender \
  --disable-pango --disable-xpm --disable-xmu --disable-xinerama --disable-nls --disable-icons
make -C src LDFLAGS="$LDFLAGS -lX11 -lXext -lxcb -lXau -lXdmcp"      # libs must come after the objects
strip -o ../jwm.bin src/jwm   # -> third_party/xorg/jwm
