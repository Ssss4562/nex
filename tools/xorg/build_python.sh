#!/bin/bash
set -e
S=/home/claude/xorg/src; Z=/home/claude/xorg/zroot; mkdir -p $Z
echo "== zlib"
if [ ! -f $Z/lib/libz.a ]; then
cd $S; rm -rf zlibsrc; mkdir zlibsrc; tar xf $(ls zlib_*.orig.tar.* | grep -v asc | head -1) -C zlibsrc --strip-components=1
cd zlibsrc; CC=/opt/musl32/bin/musl-gcc CFLAGS="-Os -fno-pie -idirafter /opt/musl32/kinc" ./configure --static --prefix=$Z >/tmp/zlib_cfg.log 2>&1; make -j4 >/tmp/zlib_mk.log 2>&1; make install >/tmp/zlib_in.log 2>&1; ls $Z/lib
fi
echo "== python unpack"
cd $S; rm -rf pysrc pybuild; mkdir pysrc pybuild; tar xJf python3.12_3.12.3.orig.tar.xz -C pysrc --strip-components=1
cat > $S/py_config.site <<EOF
ac_cv_file__dev_ptmx=no
ac_cv_file__dev_ptc=no
ac_cv_buggy_getaddrinfo=no
EOF
for m in _ctypes _ctypes_test _sqlite3 _ssl _hashlib _dbm _gdbm _bz2 _lzma _curses _curses_panel _tkinter readline _uuid xxlimited xxlimited_35 _testcapi _testinternalcapi _testbuffer _testimportmultiple _testmultiphase _xxtestfuzz _crypt nis ossaudiodev spwd; do echo py_cv_module_$m=n/a >> $S/py_config.site; done
cd pybuild
export CONFIG_SITE=$S/py_config.site
CC=/opt/musl32/bin/musl-gcc ../pysrc/configure --prefix=/usr --host=i686-linux-musl --build=x86_64-linux-gnu --with-build-python=/usr/bin/python3.12 --disable-ipv6 --without-ensurepip --disable-shared --disable-test-modules --without-readline --with-pymalloc CFLAGS="-Os -fno-pie -idirafter /opt/musl32/kinc -I$Z/include" CPPFLAGS="-I$Z/include" LDFLAGS="-static -no-pie -L$Z/lib -Wl,-Ttext-segment=0x40000000 -Wl,-z,norelro" >/tmp/py_cfg.log 2>&1
echo "== configured"; tail -3 /tmp/py_cfg.log
sed -i 's/^\*shared\*/*static*/' Modules/Setup.stdlib
grep -n '^\*' Modules/Setup.stdlib | head
echo "== make"
make -j4 >/tmp/py_mk.log 2>&1 || { echo MAKE-FAILED; tail -20 /tmp/py_mk.log; exit 1; }
ls -la python
echo PYBUILD-DONE
