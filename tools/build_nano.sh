#!/bin/sh
# Rebuilds third_party/nano/nano (static i386 musl). Needs /opt/musl32 (see build_third_party.sh) and the
# kernel headers symlinked to /opt/musl32/kinc (linux/, asm/, asm-generic/ - nano includes linux/vt.h).
# Sources: nano 7.2 and ncurses 6.4-20240113 (archive.ubuntu.com/ubuntu/pool/main/{n/nano,n/ncurses}).
set -e
W=${W:-/tmp/nanobuild}; SR=$W/sysroot; mkdir -p $W; cd $W
export CC=/opt/musl32/bin/musl-gcc
tar xzf ncurses_*.orig.tar.gz; (cd ncurses-6.4*; CFLAGS="-Os -fno-pie" LDFLAGS="-static -no-pie" ./configure --prefix=$SR \
  --without-shared --with-normal --without-debug --without-cxx --without-cxx-binding --without-ada --without-manpages \
  --without-tests --disable-database --with-fallbacks="linux,vt100,xterm,xterm-256color,ansi" --enable-widec \
  --without-gpm --disable-stripping --disable-rpath --without-progs && make -j8 && make install)
tar xJf nano_7.2.orig.tar.xz; cd nano-7.2
CFLAGS="-Os -fno-pie -I$SR/include -I$SR/include/ncursesw -idirafter /opt/musl32/kinc" \
LDFLAGS="-static -no-pie -L$SR/lib -Wl,-Ttext-segment=0x40000000 -Wl,-z,norelro" \
NCURSESW_CFLAGS="-I$SR/include/ncursesw" NCURSESW_LIBS="-L$SR/lib -lncursesw" \
./configure --host=i386-linux-musl --disable-nls --disable-libmagic --disable-speller --disable-browser --disable-mouse \
  --enable-utf8 --disable-extra --with-wordbounds
make -j8 && strip -o ../nano src/nano && echo "built $W/nano  (-> third_party/nano/nano)"
# NOTE: Nex only loads ELF files linked at 0x40000000 (-Ttext-segment), like every other binary in third_party/.
