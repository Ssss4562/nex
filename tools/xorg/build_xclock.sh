#!/bin/bash
S=/home/claude/xorg/src; P=/home/claude/xorg/sysroot; cd $S

export CC=/opt/musl32/bin/musl-gcc CC_FOR_BUILD=gcc
export CFLAGS="-Os -fno-pie -w -idirafter /opt/musl32/kinc -I$P/include"
export CPPFLAGS="-I$P/include"
export LDFLAGS="-static -no-pie -L$P/lib"
export PKG_CONFIG="pkg-config --static" PKG_CONFIG_LIBDIR=$P/lib/pkgconfig:$P/share/pkgconfig PKG_CONFIG_PATH=
export LIBS=""
unpack(){ rm -rf $2; mkdir $2; tar xf $1 -C $2 --strip-components=1; }
build(){ n=$1; shift; [ -f $P/.done_$n ] && { echo "skip $n"; return; }; f=$(ls ${n}_*.orig.tar.gz ${n}_*.orig.tar.xz 2>/dev/null | head -1); [ -z "$f" ] && f=$(ls ${n}_*.tar.gz | head -1); echo "=== $n ($f)"; unpack $f b_$n; [ $n = libxcb ] && sed -i "s/namecount\[tname\]/namecount.get(tname,0)/g" b_$n/src/c_client.py
  (cd b_$n && ./configure --prefix=$P --host=i386-linux-musl --disable-shared --enable-static --disable-docs --disable-specs "$@" >/tmp/xc_cfg_$n.log 2>&1 && make -j8 >/tmp/xc_mk_$n.log 2>&1 && make install >/tmp/xc_in_$n.log 2>&1 && touch $P/.done_$n) || { echo "FAILED: $n"; tail -5 /tmp/xc_cfg_$n.log /tmp/xc_mk_$n.log 2>/dev/null | cut -c1-200; exit 1; }; }
export PYTHON=python3
export PYTHONPATH=/usr/lib/python3/dist-packages
build libxau
build libxdmcp
build libxcb --disable-devel-docs --without-doxygen
build libx11 --disable-xf86bigfont
build libxext
build libice
build libsm --without-libuuid
build libxt
build libxmu
build libxfixes
build libxi
build libxrender
build libxpm --disable-open-zfile --disable-stat-zfile
build libxaw
echo XCLIENT-LIBS-DONE
