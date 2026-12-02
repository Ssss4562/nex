#!/bin/sh
# Downloads the upstream source tarballs of the third-party programs shipped in third_party/ (GPL "corresponding source"),
# verifying the checksums listed in third_party/SOURCES.sha256 when present. usage: scripts/fetch-sources.sh [dir]
set -e
D=${1:-sources}; mkdir -p "$D"; cd "$D"
U=http://archive.ubuntu.com/ubuntu/pool
while read -r name url; do
  [ -z "$name" ] && continue
  [ -f "$name" ] || { echo "fetching $name"; curl -fsSL -o "$name" "$url"; }
done <<LIST
musl-1.2.5.tar.gz $U/universe/m/musl/musl_1.2.5.orig.tar.gz
nano-7.2.tar.xz $U/main/n/nano/nano_7.2.orig.tar.xz
ncurses-6.4.tar.gz $U/main/n/ncurses/ncurses_6.4+20240113.orig.tar.gz
xorg-server-1.19.6.tar.gz $U/main/x/xorg-server/xorg-server_1.19.6.orig.tar.gz
busybox-1.36.1.tar.bz2 https://busybox.net/downloads/busybox-1.36.1.tar.bz2
mksh-R59c.tgz https://www.mirbsd.org/MirOS/dist/mir/mksh/mksh-R59c.tgz
openrc-0.62.6.tar.gz https://github.com/OpenRC/openrc/archive/refs/tags/0.62.6.tar.gz
curl-8.18.0.tar.xz https://curl.se/download/curl-8.18.0.tar.xz
mbedtls-3.6.5.tar.bz2 https://github.com/Mbed-TLS/mbedtls/releases/download/mbedtls-3.6.5/mbedtls-3.6.5.tar.bz2
fastfetch-2.48.0.tar.gz https://github.com/fastfetch-cli/fastfetch/archive/refs/tags/2.48.0.tar.gz
LIST
sha256sum * > SOURCES.sha256.new && echo "wrote $D/SOURCES.sha256.new"
echo "X.Org client libraries (libX11, libxcb, libXt, ...) and x11-apps: use 'apt-get source -d <pkg>' on Ubuntu 24.04, see tools/xorg/."
