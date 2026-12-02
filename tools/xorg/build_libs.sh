#!/bin/bash
set -e
S=/home/claude/xorg/src; P=/home/claude/xorg/sysroot; mkdir -p $P; cd $S
export CC=/opt/musl32/bin/musl-gcc
export CFLAGS="-Os -fno-pie -idirafter /opt/musl32/kinc"
export LDFLAGS="-static -no-pie -L$P/lib"
export PKG_CONFIG_LIBDIR=$P/lib/pkgconfig:$P/share/pkgconfig PKG_CONFIG_PATH= PKG_CONFIG_SYSROOT_DIR=
export CPPFLAGS="-I$P/include"
unpack(){ rm -rf $2; mkdir $2; tar xf $1 -C $2 --strip-components=1; }
step(){ echo "=== $1"; }
[ -f $P/lib/libz.a ] || { step zlib; unpack zlib_1.3.dfsg.orig.tar.xz zlib; (cd zlib && ./configure --prefix=$P --static >/dev/null && make -j8 >/dev/null && make install >/dev/null); }
for n in libfontenc; do
  step $n; f=$(ls ${n}_*.orig.tar.gz | head -1); unpack $f $n
  (cd $n && ./configure --prefix=$P --host=i386-linux-musl --disable-shared --enable-static --disable-docs --disable-specs --without-doc >/tmp/cfg_$n.log 2>&1 && make -j8 >/tmp/mk_$n.log 2>&1 && make install >/tmp/in_$n.log 2>&1)
done
step libxkbfile; unpack libxkbfile_1.1.0.orig.tar.gz libxkbfile; (cd libxkbfile && X11_CFLAGS="-I$P/include" X11_LIBS="" XKBFILE_CFLAGS= ./configure --prefix=$P --host=i386-linux-musl --disable-shared --enable-static >/tmp/cfg_libxkbfile.log 2>&1 && make -j8 >/tmp/mk_libxkbfile.log 2>&1 && make install >/tmp/in_libxkbfile.log 2>&1)
step pixman; unpack pixman_0.42.2.orig.tar.gz pixman; (cd pixman && ./configure --prefix=$P --host=i386-linux-musl --disable-shared --enable-static --disable-gtk --disable-openmp --disable-libpng --disable-mmx --disable-sse2 --disable-ssse3 >/tmp/cfg_pixman.log 2>&1 && make -j8 -C pixman >/tmp/mk_pixman.log 2>&1 && make install -C pixman >/tmp/in_pixman.log 2>&1 && make install -C . >/dev/null 2>&1 || true)
step libxfont; unpack libxfont_2.0.6.orig.tar.gz libxfont; (cd libxfont && ./configure --prefix=$P --host=i386-linux-musl --disable-shared --enable-static --disable-freetype --disable-devel-docs --disable-fc >/tmp/cfg_libxfont.log 2>&1 && make -j8 >/tmp/mk_libxfont.log 2>&1 && make install >/tmp/in_libxfont.log 2>&1)
echo LIBS-DONE
