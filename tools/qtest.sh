#!/bin/bash
# usage: qtest.sh "cmd1" "cmd2" ...   -> boots headless, sends commands over serial
cd /home/claude/nex
( sleep 3; for c in "$@"; do printf '%s\n' "$c"; sleep 1.2; done; sleep 1 ) | timeout 40 qemu-system-i386 -kernel build/nex.bin -initrd build/initrd.img -m 128M -display none -serial stdio -no-reboot -vga std -nic user,model=rtl8139 -drive file=/tmp/nex-test.img,format=raw,if=ide 2>&1
