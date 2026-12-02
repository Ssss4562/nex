#!/bin/sh
# Documentation-as-script: how the prebuilt binaries in third_party/ were produced (Ubuntu 24.04 host).
# Everything is built static against musl for i386 and linked at 0x40000000 (Nex user base):
#   LDFLAGS="-static -Wl,-Ttext-segment=0x40000000 -Wl,-z,norelro -no-pie"   CFLAGS="-O2 -fno-pie -no-pie"
set -e
apt-get install -y gcc-multilib meson ninja-build pkg-config
# 1. musl 1.2.5 (i386, static) -> /opt/musl32 ; the musl-gcc wrapper needs:  exec gcc -m32 "$@" -specs ... -Wl,-melf_i386
#    ./configure --target=i386 --prefix=/opt/musl32 --disable-shared CC="gcc -m32" AR=ar RANLIB=ranlib && make && make install
# 2. Linux uapi headers for busybox/openrc: cp -r /usr/include/{linux,asm-generic} /usr/include/x86_64-linux-gnu/asm /opt/kheaders
# 3. busybox 1.36.1: make defconfig; CONFIG_STATIC=y, EXTRA_CFLAGS="-I/opt/kheaders", EXTRA_LDFLAGS=<above>,
#    disable TC, PAM, MTD/UBI tools, modules, login/getty/su; make CC=/opt/musl32/bin/musl-gcc
# 4. mksh R59c: CC=musl-gcc LDFLAGS=... TARGET_OS=Linux sh Build.sh -r
# 5. mbedTLS 3.6.5: make lib CC=musl-gcc ; copy library/*.a + include/{mbedtls,psa} to /opt/mbedtls32
#    curl 8.18.0: ./configure --host=i686-linux-musl --disable-shared --with-mbedtls=/opt/mbedtls32 \
#       --with-ca-bundle=/etc/ssl/certs/ca-certificates.crt --without-{libpsl,zlib,brotli,zstd,libidn2,nghttp2} \
#       --disable-{ldap,ipv6,threaded-resolver,unix-sockets,docs,manual} ... && make
# 6. libcap 2.78 (libcap.a only, BUILD_CC=gcc CC=musl-gcc) -> /opt/libcap32 (+ libcap.pc)
#    OpenRC 0.62.6: meson setup --cross-file cross.txt --prefix=/ --sbindir=/sbin --bindir=/bin --libdir=/lib \
#       --libexecdir=/libexec --sysconfdir=/etc -Dos=Linux -Dpam=false -Dselinux=disabled -Daudit=disabled \
#       -Dnewnet=false -Dsysvinit=false -Dshell=/bin/sh ; ninja ; DESTDIR=... meson install ; tools/pack_openrc.py
# 7. Lua 5.4.9 (demo package): make -C src CC="musl-gcc -static ..." lua luac
echo "see comments"
