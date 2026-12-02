#!/bin/sh
# usage: mkrunlevels.sh <rootfs>
R="$1/etc/runlevels"; mkdir -p "$R/sysinit" "$R/boot" "$R/default" "$R/shutdown"
ln -sf /etc/init.d/nex-dev     "$R/sysinit/nex-dev"
ln -sf /etc/init.d/nex-sysinit "$R/boot/nex-sysinit"
ln -sf /etc/init.d/nex-net     "$R/default/nex-net"
ln -sf /etc/init.d/local       "$R/default/local"
