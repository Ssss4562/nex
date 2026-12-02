#!/bin/bash
S=/home/claude/xorg/src; P=/home/claude/xorg/sysroot; OUT=/home/claude/nex-0.01/third_party/xorg/xapps
mkdir -p $OUT $OUT/app-defaults
. /tmp/xc_env.sh
export LDFLAGS="-static -no-pie -L$P/lib -Wl,-Ttext-segment=0x40000000 -Wl,-z,norelro"
cd $S; rm -rf xa; mkdir xa
tar xzf x11-apps_7.7+11build3.tar.gz -C xa --strip-components=1
for a in xcalc xlogo oclock ico xgc xmag xwd xwud xload xbiff xmore xclipboard xconsole xditview bitmap x11perf xman; do
  echo "=== $a"
  ( cd xa/$a && ./configure --prefix=/usr --host=i386-linux-musl --without-xft --without-xkb --with-appdefaultdir=/usr/share/X11/app-defaults >/tmp/xa_cfg_$a.log 2>&1 && make -j4 >/tmp/xa_mk_$a.log 2>&1 && cp $a $OUT/ && strip -s $OUT/$a ) && echo "OK $a" || echo "FAILED $a"
  for f in xa/$a/app-defaults/* xa/$a/*.ad; do [ -f "$f" ] && cp "$f" $OUT/app-defaults/ 2>/dev/null; done
done
echo XAPPS-DONE
