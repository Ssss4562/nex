#!/bin/sh
# Boot smoke test in QEMU.  usage: scripts/smoke.sh x86_32|x86_64|arm      (exit 0 = booted)
set -e
ARCH=${1:-x86_32}
cd "$(dirname "$0")/.."
make "${ARCH}_defconfig" >/dev/null
make -j"$(nproc)"
LOG=$(mktemp)
case "$ARCH" in
 x86_64) timeout 25 qemu-system-x86_64 -kernel build/nex64.bin -m 256M -display none -serial stdio -no-reboot >"$LOG" 2>&1 || true; MARK="NEX-X64-OK" ;;
 arm)    timeout 25 qemu-system-arm -M virt -cpu cortex-a15 -m 128M -nographic -kernel build/nex-arm.elf >"$LOG" 2>&1 || true; MARK="NEX-ARM-OK" ;;
 x86_32) timeout 60 qemu-system-i386 -kernel build/nex.bin -initrd build/initrd.img -m 128M -display none -serial stdio -no-reboot -nic user,model=e1000 </dev/null >"$LOG" 2>&1 || true; MARK="Starting local" ;;
 *) echo "unknown arch $ARCH"; exit 2 ;;
esac
if grep -aq "$MARK" "$LOG"; then echo "SMOKE $ARCH: OK ($MARK)"; rm -f "$LOG"; exit 0; fi
echo "SMOKE $ARCH: FAILED - marker '$MARK' not found; last output:"; tail -n 30 "$LOG" | tr -d '\r'; exit 1
