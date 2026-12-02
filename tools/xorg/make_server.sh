#!/bin/bash
cd /home/claude/xorg/src/xorg-server-1.19.6
make -j8 CWARNFLAGS='-w' CFLAGS='-Os -fno-pie -idirafter /opt/musl32/kinc -I/home/claude/xorg/sysroot/include -fcommon -fno-strict-aliasing -w' > /tmp/xmake.log 2>&1
echo MAKE-EXIT=$? >> /tmp/xmake.log
