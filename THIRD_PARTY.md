# Third-party software

Prebuilt static i386/musl programs live in `third_party/` and are copied into the initrd. They are separate works with
their own licenses. Some are GPL (BusyBox GPL-2.0, nano GPL-3.0): the **corresponding source** is the upstream release
named below (exact versions); `scripts/fetch-sources.sh` downloads them and the build recipes are in `tools/`.
If you redistribute a Nex ISO, offer that source too. The ISO also contains GRUB (GPL-3.0, from `grub-mkrescue`).

| component | version | license | role |
|-----------|---------|---------|------|
| musl libc | 1.2.5 | MIT | C library for all userland |
| BusyBox | 1.36.1 | GPL-2.0 | coreutils, ping, wget, tar, vi, ... (360 applets) |
| mksh | R59c | MirOS (BSD-style) | default shell (`/bin/sh`) |
| OpenRC | 0.62.6 | BSD-2-Clause | service manager / runlevels |
| curl | 8.18.0 | curl (MIT-style) | HTTP/HTTPS/FTP client |
| Mbed TLS | 3.6.5 | Apache-2.0 | TLS for curl |
| libcap | 2.78 | BSD-3 / GPL-2 | OpenRC dependency |
| X.Org server (Xfbdev/kdrive) | 1.19.6 | MIT/X11 | real X server on /dev/fb0, tools/xorg/ (+ libXfont2 2.0.6, pixman 0.42.2, libfontenc, libxkbfile, zlib) |
| JWM | 2.4.3 | MIT | window manager (`/usr/bin/jwm`, config `/etc/system.jwmrc`), static build, optional features off |
| X bitmap fonts (misc-fixed subset from xfonts-base) | 1.0.5 | public domain | `/usr/share/fonts/X11/misc` (incl. KOI8-R / ISO8859-5 Cyrillic) |
| fastfetch | 2.48.0 | MIT | system info (`fastfetch`), real C build, tools/build_fastfetch.sh |
| GNU nano | 7.2 | GPL-3.0 | text editor (`nano`), tools/build_nano.sh |
| ncurses | 6.4-20240113 | MIT-style | curses for nano (static, built-in terminfo fallbacks, no database) |
| Lua | 5.4.9 | MIT | demo package in `packages/` |
| Kconfiglib | 14.1.0 | ISC | vendored in `scripts/kconfig/` (`make menuconfig`), license in `scripts/kconfig/LICENSE.kconfiglib` |
| libX11, libxcb, libXt, libXmu, libXext, libXi, libXfixes, libICE, libSM, x11-apps (xeyes) | 1.8.7 / 1.15 / 1.2.1 / ... | MIT/X11 | statically linked into `third_party/xorg/xeyes` (recipe `tools/xorg/build_xclients.sh`) |
| DejaVu Sans Mono | - | Bitstream Vera | source of the generated 8x16 console font |

The `notux-kernel` project (https://github.com/notux-dev/notux-kernel, MIT) was the inspiration for the
Linux-ABI + musl + mksh + OpenRC direction. No source code was copied from it: Nex is a 32-bit design
and its Linux ABI layer was written for this tree.

## ACPICA (AML interpreter) — third_party/acpica
Release R2025_04_04 from https://github.com/acpica/acpica, components `dispatcher events executer hardware namespace parser resources tables utilities`
(debugger and disassembler removed; `resources/rsdump.c` removed). Only change to upstream files: `include/platform/acenv.h` selects the new `acnex.h` platform header.
Licence: dual BSD-3-Clause / GPL-2.0 (the BSD option is used), see the headers of each file. OS layer: `kernel/acpi_osl.c`; integration: `kernel/acpi_aml.c`.

## nmap 7.99 — third_party/nmap
Built from https://github.com/nmap/nmap (tag v7.992) with the bundled libpcap, libdnet, pcre2 and zlib, without OpenSSL/Lua/ncat/nping/ndiff/zenmap, using the
LLVM 18.1.8 libc++ SDK (`tools/cxx/build_libcxx.sh`, `tools/cxx/nex-c++`). Licence: Nmap Public Source License (NPSL), see `third_party/nmap/LICENSE`.
nmap runs in privileged mode on the new raw sockets, AF_PACKET (TPACKET_V2 ring) and AF_NETLINK (SYN scans, ARP/ICMP discovery, route lookup). Non-root users automatically get connect scans.

## opendoas 6.8.2 — third_party/doas
https://github.com/Duncaen/OpenDoas (OpenBSD `doas` port). Built static against musl with `--without-pam --without-timestamp --with-shadow`. ISC/BSD licence, see `third_party/doas/LICENSE`. Setuid root via `rootfs-modes.txt`; default `/etc/doas.conf` lets the `wheel` group in (password required).

## nginx 1.28.0 — third_party/nginx
https://github.com/nginx/nginx (tag release-1.28.0), static i386 musl build: epoll + poll, no PCRE/zlib/SSL (rebuilt from source from the PR author's recipe; configure flags are in `tools/build_third_party.sh`). BSD-2-Clause, see `third_party/nginx/LICENSE`.

## htop 3.5.3 — third_party/htop
https://github.com/htop-dev/htop (tag 3.5.3), static i386 musl build with ncurses 6.4 (wide characters, built from the Ubuntu `ncurses_6.4+20240113` source; terminfo entries for linux, vt100, xterm, xterm-256color and ansi are compiled in). htop: GPL-2.0-or-later (`third_party/htop/LICENSE`); ncurses: X11/MIT-style licence.
