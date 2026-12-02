#!/bin/sh
# Builds the 32-bit musl toolchain Nex needs for its userland (-> /opt/musl32). Needs: gcc-multilib, curl or wget, make.
# usage: sudo scripts/setup-musl32.sh
set -e
PREFIX=${PREFIX:-/opt/musl32}
V=1.2.5
W=$(mktemp -d); cd "$W"
URL=https://musl.libc.org/releases/musl-$V.tar.gz
if command -v curl >/dev/null; then curl -fsSLO "$URL" || curl -fsSL -o musl-$V.tar.gz "http://archive.ubuntu.com/ubuntu/pool/universe/m/musl/musl_$V.orig.tar.gz"
else wget -q "$URL" || wget -q -O musl-$V.tar.gz "http://archive.ubuntu.com/ubuntu/pool/universe/m/musl/musl_$V.orig.tar.gz"; fi
mkdir src; tar xzf musl-$V.tar.gz -C src --strip-components=1; cd src
CC="gcc -m32" AR=ar RANLIB=ranlib CFLAGS="-O2 -fno-pie" ./configure --prefix="$PREFIX" --disable-shared --target=i386 >/dev/null
make -j"$(nproc)" >/dev/null; make install >/dev/null
# the stock wrapper loses -m elf_i386 (musl-gcc.specs overrides the linker spec)
cat > "$PREFIX/bin/musl-gcc" <<WRAP
#!/bin/sh
exec gcc -m32 -Wl,-melf_i386 "\$@" -specs "$PREFIX/lib/musl-gcc.specs"
WRAP
chmod +x "$PREFIX/bin/musl-gcc"
# kernel uapi headers that some packages (nano, busybox, openrc) include
mkdir -p "$PREFIX/kinc"; ln -sfn /usr/include/linux "$PREFIX/kinc/linux"; ln -sfn /usr/include/asm-generic "$PREFIX/kinc/asm-generic"
[ -d /usr/include/x86_64-linux-gnu/asm ] && ln -sfn /usr/include/x86_64-linux-gnu/asm "$PREFIX/kinc/asm" || ln -sfn /usr/include/asm "$PREFIX/kinc/asm"
echo "musl $V installed in $PREFIX"
