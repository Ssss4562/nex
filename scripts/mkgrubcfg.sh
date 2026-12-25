#!/bin/sh
# usage: mkgrubcfg.sh VERSION EMBED_INITRD USB VGA_FALLBACK CMDLINE   (values y or empty)
V=$1; EMB=$2; USB=$3; VGA=$4; CL=$5
echo 'insmod all_video'; echo 'insmod gfxterm'
# biggest sensible mode first: virtual machines (VirtualBox, VMware) have no EDID, so a leading 'auto' gives them 640x480; on a real laptop the
# firmware only lists modes the panel can show, so the first listed one is used, 'auto' (EDID preferred) is the last resort
echo 'set gfxmode=1920x1080x32,1920x1080,1920x1200,1600x1200,1600x900,1440x900,1366x768,1280x1024,1280x800,1280x720,1152x864,1024x768,800x600,auto'
echo 'terminal_output gfxterm'; echo 'set gfxpayload=keep'; echo 'set timeout=5'
entry() { # title, opts, kernel
  echo "menuentry \"Nex $V$1\" {"
  echo " multiboot $3 $2 $CL"
  [ "$3" = /boot/nex.bin ] && echo " module /boot/initrd.img"
  echo " boot"; echo "}"
}
if [ "$EMB" = y ]; then K=/boot/nex-full.bin; else K=/boot/nex.bin; fi
entry "" "" $K
[ "$USB" = y ] && entry " (USB HID: EHCI keyboard/mouse, experimental)" usb $K
[ "$VGA" = y ] && entry " (nofb: VGA text console)" nofb $K
[ "$EMB" = y ] && entry " (initrd as boot-loader module)" "" /boot/nex.bin
exit 0
