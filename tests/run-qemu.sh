#!/bin/bash
# Builds the test programs in tests/*.c against musl, puts them into the initrd, boots Nex in QEMU and runs them.
# usage: tests/run-qemu.sh [prog ...]     (default: all)   needs /opt/musl32 (scripts/setup-musl32.sh) and qemu-system-i386
set -e; cd "$(dirname "$0")/.."
progs=${@:-$(ls tests/*.c | xargs -n1 basename | sed 's/\.c$//')}
mkdir -p rootfs/usr/bin
for p in $progs; do
  /opt/musl32/bin/musl-gcc -static -O1 -Wl,-Ttext-segment=0x40000000 -Wl,-z,norelro -fno-pie -no-pie -pthread -idirafter /opt/musl32/kinc tests/$p.c -o rootfs/usr/bin/t-$p
done
make >/dev/null
trap 'for p in $progs; do rm -f rootfs/usr/bin/t-$p; done' EXIT
dd if=/dev/zero of=/tmp/nex-test-disk.img bs=1M count=8 2>/dev/null
( sleep 22; for p in $progs; do echo "t-$p"; sleep 12; done; sleep 2 ) | timeout ${QEMU_TIMEOUT:-$((30+12*$(echo $progs | wc -w)))} qemu-system-i386 -kernel build/nex.bin -initrd build/initrd.img -m 512M -display none -serial stdio -nic none -drive file=/tmp/nex-test-disk.img,format=raw,if=ide | sed 's/\x1b\[[0-9;]*[A-Za-z]//g' | tr -d '\r' | grep -v "\[wd\]"
