#!/bin/bash
cd "$(dirname "$0")"
[ -f nex-disk.img ] || dd if=/dev/zero of=nex-disk.img bs=1M count=64 2>/dev/null
case "$1" in
  iso)    exec qemu-system-i386 -cdrom build/nex.iso -m 256M -vga std -nic user,model=rtl8139 -drive file=nex-disk.img,format=raw,if=ide ;;
  serial) exec qemu-system-i386 -kernel build/nex.bin -initrd build/initrd.img -m 256M -vga std -nic user,model=rtl8139 -drive file=nex-disk.img,format=raw,if=ide -display none -serial stdio ;;
  *)      exec qemu-system-i386 -kernel build/nex.bin -initrd build/initrd.img -m 256M -vga std -nic user,model=rtl8139 -drive file=nex-disk.img,format=raw,if=ide -serial stdio ;;
esac
