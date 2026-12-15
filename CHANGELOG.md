# Changelog

## Unreleased

### Added (web server)
- **nginx 1.28.0** (`PKG_NGINX`, PR #3; binary rebuilt from source): worker runs as `nobody`, master as root for port 80; `ioctl(FIOASYNC)` accepted so nginx can fork its worker

### Added (virtual terminals and console)
- **Virtual terminals**: six consoles (`/dev/tty1`..`tty6`, `/dev/tty0` = visible one) with their own screen, cursor, colours and tty. Switch with Alt+F1..F6 or Alt+Left/Right; `init` starts `getty`/`login` on tty2..tty4, tty1 stays the root shell (also the serial console)
- **Scrollback**: Shift+PgUp/PgDn (half a screen), Shift+Home/End (top/bottom), 500 lines per console
- **Font scaling** for high-resolution screens (x2 from 1600 px, x3 from 3200 px wide, `fontscale=N` on the command line) and a larger cell grid (256x100)
- **/dev/kmsg** now delivers the whole kernel log from its start as plain text and ends with EOF, so `more`, `less`, `grep`, `wc` work; `/dev/xconsole` stays the live tail; the log ring is 256 KB
- `startx` starts the complete desktop (`nexdesk`: panel, wallpaper, icons, window manager, terminal) when it is installed

### Added (raw networking)
- **Raw IPv4 sockets** for every protocol (root only) with `IP_HDRINCL`/`IPPROTO_RAW`; **AF_PACKET** (`SOCK_RAW`/`SOCK_DGRAM`, bind to an interface, send and capture whole Ethernet frames incl. our own outgoing frames and a `lo` capture) with a **TPACKET_V2 receive ring** (`PACKET_RX_RING`, `mmap` of the ring, `PACKET_HDRLEN`); **AF_NETLINK/NETLINK_ROUTE** (link/address/route dumps and route lookups, so `getifaddrs()`, `if_nameindex()` and `ip` work); `SIOCGIFNAME`, `SIOCGSTAMP`, `SIOCETHTOOL` (timestamp info). Verified with libpcap through **nmap -sS / -sn** (tests: `tests/raw-sockets.c`, `tests/packet-ring.c`)

### Changed (network permissions)
- Raw sockets need root; `bind` to ports below 1024 needs root; unprivileged ICMP echo ("ping") datagram sockets (`SOCK_DGRAM`+`IPPROTO_ICMP`) for everybody. `tests/net-perms.c`

### Added (desktop)
- **Desktop session** (PR #2): `nexdesk` starts Xfbdev + JWM + `nxdesk` (wallpapers, icons, context menus, rename/delete), `nxpanel` (start menu, task chips, clock) and `nxsettings`. Hardened: "Open in terminal" passes the file name as an argument instead of pasting it into a shell command

### Added (BSD tools)
- **doas** (opendoas 6.8.2, `PKG_DOAS`): setuid privilege escalation configured by `/etc/doas.conf`, authenticates against `/etc/shadow`; covered by `tests/accounts.sh` (28 checks)

### Added (network tools)
- **nginx 1.28.0** (`PKG_NGINX`, `third_party/nginx`): static i386 musl build (epoll, no PCRE/zlib), config in `/etc/nginx/nginx.conf`, site root `/usr/share/nginx/html`, listens on port 80 as root
- **nmap 7.99** (`PKG_NMAP`, `third_party/nmap`): connect scans, ping, service detection and DNS work (nsock uses the new epoll). No raw sockets / netlink in the kernel yet, so it runs in unprivileged mode by default

### Added (users and permissions)
- **Real multi-user support**: per-process credentials and groups, inode owners, permission checks everywhere in the VFS, setuid/setgid executables, sticky and setgid directories, `chown`/`chmod`/`access`/`utimensat`, signal and root-only syscall checks, ownership in the disk snapshot (`NXS2`), `/proc/<pid>` owners. `su`, `adduser`, `usermod`, `groupadd` etc. now actually change privileges. BusyBox 1.36.1 rebuilt from source with `CONFIG_FEATURE_SUID` (config in `third_party/busybox/busybox.config`); `rootfs-modes.txt` sets the setuid bit. `tests/accounts.sh` (25 checks). Merged PR #1 (accounts tool family, AF_UNIX queues, `link(2)`, quiet console); `userdel -r` no longer goes through a shell
### Added (ACPI / AML, kernel command line)
- **AML interpreter**: ACPICA R2025_04_04 ported (`third_party/acpica`, OS layer `kernel/acpi_osl.c`). Batteries (`_BIF/_BIX/_BST`), AC adapters (`_PSR`), thermal zones (`_TMP/_CRT/_PSV/_HOT`), a polled embedded-controller driver for EC operation regions (needed for laptop batteries; untested on real hardware) and power-off via `_PTS`/`\_S5` are exposed as `/proc/acpi/{battery,ac,thermal,devices}`. Verified in QEMU with a test SSDT (`tests/acpi-battery-test.asl`, `-acpitable file=...`). No S3 suspend yet (needs a real-mode resume trampoline)
- **Kernel command line** (`kernel/cmdline.c`): built-in + boot-loader line, `/proc/cmdline`, `init=PATH`, `quiet`, `video=WxH`, `acpi_verbose`, unknown `key=value` to init's environment and other words to its arguments (`--` ends kernel parameters), `cmdline_has/get/int` API
### Added (accounts)
- **User and group management**, Debian style: BusyBox rebuilt with the full applet set (`adduser`, `addgroup`, `deluser`, `delgroup`, `passwd`, `chpasswd`, `cryptpw`, `mkpasswd`, `su`, `login`, `getty`, `sulogin`, `vlock`, `setpriv`, `setuidgid`, ...; 392 applets, passwords hashed with SHA-512 by default) plus `/usr/sbin/usertool`, one binary dispatched on `argv[0]` that implements `useradd`, `usermod`, `userdel`, `groupadd`, `groupmod`, `groupdel` and `chage` over `/etc/passwd`, `/etc/group` and `/etc/shadow` (temp file + rename, so a crash never leaves half a database). Ships `/etc/shadow`, `/etc/login.defs`, `/etc/default/useradd` and `/etc/skel`; `wheel` moves to gid 998 because `uucp` already owns 10. New `docs/ACCOUNTS.md`, `user/musl/usertool.c`; `memtest` probe for the musl userland

### Fixed (kernel)
- `ioctl(FIOASYNC)` returned `ENOTTY` on every descriptor; nginx 1.28 treats that as fatal in `ngx_spawn_process` and never forks its workers (the master silently spins in its SIGALRM retry loop). FIOASYNC is now accepted on all descriptor types (SIGIO plumbing itself is still unimplemented)
- AF_UNIX sockets had a 4 KB queue and a non-blocking write could return short, which the X server and its clients both treat as a broken connection (`XIO: fatal IO error`); the queue is now 256 KB and a write that has already moved bytes waits for the reader instead of reporting a partial count
- A 128 MB guest ran out of memory building the `XListFonts` reply (five 786 KB answers) and the X server died; `run.sh` now boots with 256 MB
- `link(2)`/`linkat(2)` returned `EPERM`, so `passwd` could not keep its `/etc/passwd-` and `/etc/shadow-` backups; they are now served as a copy of the inode, since the VFS has no link counts. `setgroups` is accepted and `getgroups` reports an empty list, which is what `su` needs on a single-user kernel
- The idle watchdog dumped the task table every two seconds and the boot-time syscall trace logged every unimplemented call; the watchdog now reports only a real stall and `sys_trace` defaults to 0
- The userland is built with `-mno-sse -mno-sse2 -mno-mmx` (the kernel sets CR4.PSE but not CR4.OSFXSR, so SSE instructions fault with `#UD`)

### Added (audio)
- **Kernel software mixer** for `/dev/dsp` and `/dev/audio`: every open is an independent stream (own rate/format/channels), streams are summed with saturation into the DMA ring; **/dev/mixer** (OSS `SOUND_MIXER_VOLUME`/`PCM`) for master volume. Verified by recording QEMU HDA output (two simultaneous tones, half volume). HDA MMIO window is now mapped (fixes a page fault when the controller BAR lies outside the NIC window). `tests/audio-mix.c`

### Added (boot)
- **UEFI boot**: `make iso` builds a hybrid BIOS+UEFI image (needs `grub-efi-amd64-bin`); Nex boots under OVMF. RAM size and holes now come from the memory map (UEFI GRUB reports only a 7 MB `mem_upper`), and the ACPI RSDP is found in ACPI reclaimable memory when the firmware does not provide it in the BIOS areas. `tests/uefi-boot.sh`

### Added (video)
- **GPU driver** (`kernel/gpu.c`) for the Bochs/QEMU/VirtualBox VBE display: video memory size detection, run-time mode setting (`video=WxH` on the kernel command line or `FBIOPUT_VSCREENINFO`), virtual screen + `FBIOPAN_DISPLAY` page flipping, `/dev/fb0` mmap covers all video memory; text console re-layouts on mode change. Fixed `FBIOGET_FSCREENINFO` writing 80 bytes into a 68-byte struct

### Changed
- **initrd files are used in place (XIP)**: the rootfs is no longer copied into the kernel heap (copy on first write). The image now boots to a shell and runs Python with 128 MB RAM (minimum ~96 MB for a shell; 256 MB recommended for the X11 desktop); the low-RAM error message states the real requirement

### Fixed
- Loopback TCP/UDP did not work when no NIC was present (loopback queue was only drained with a NIC); generic `FIONBIO`/`FIOCLEX`/`FIONCLEX` ioctls on every file type (Python `os.set_blocking` failed on pipes, which stalled asyncio subprocesses). Python asyncio (subprocess, TCP, executor, threads) now passes `tests/python-asyncio.py`

### Added
- **epoll** (`kernel/epoll.c`): `epoll_create/create1/ctl/wait/pwait/pwait2` (level/edge/oneshot, nested, auto-removal on last close) and **eventfd/eventfd2**; Python `asyncio` now uses `EpollSelector`
- **Threads**: `clone` with `CLONE_VM|CLONE_THREAD` (shared address space, fd table, signal actions, cwd, brk/mmap via `struct grp`), `CLONE_SETTLS`, `set_tid_address`/`CLONE_CHILD_CLEARTID`, `gettid`, `tkill`/`tgkill`, `exit` vs `exit_group`, process-directed signals picked per thread, `execve` in a threaded process; **futex** (`kernel/futex.c`: WAIT/WAKE/REQUEUE/CMP_REQUEUE/WAKE_OP/*_BITSET, 32- and 64-bit timeouts). musl pthreads (mutex, cond, join, detach, cancel, TLS, semaphores) pass `tests/run-qemu.sh`; NTASK raised to 128
- **C++**: LLVM libc++/libc++abi/libunwind built for musl i386 (`tools/cxx/build_libcxx.sh`) and a host-side cross compiler `tools/cxx/nex-c++` (C++17, exceptions, RTTI, STL, iostream); `cxx-demo` in the image. `std::thread` needs the new thread support (see Threads)
- **mpg123** MP3 player (plays through `/dev/dsp`), with a 440 Hz test file in `/usr/share/sounds/`
- **ACPI** (`kernel/acpi.c`): RSDP/RSDT/XSDT/FADT/MADT parsing, real S5 power off (SLP_TYP from the DSDT `_S5_`), reboot via the ACPI reset register (keyboard controller / triple fault fallbacks), fixed power button; no AML interpreter (no battery/thermal info yet)
- **AC'97** audio backend (Intel ICH and compatibles, e.g. Realtek ALC AC'97 codecs); the HDA driver now logs the codec vendor (Realtek, Conexant, IDT, ...)
- `/dev/xconsole` and `/dev/kmsg`: live tail of the kernel log (xconsole works)
- **Audio**: Intel HD Audio driver (`kernel/audio.c`, polling) with an OSS-style `/dev/dsp` (S16LE/U8, mono/stereo, any sample rate, native 48 kHz stereo); verified in QEMU (`-device intel-hda -device hda-duplex`)
- **oksh** (OpenBSD ksh, portable port) as `/usr/bin/oksh`
- **tcc** C compiler in the image (`cc`/`tcc`/`gcc` wrapper, musl headers and libs); the ELF loader now supplies `AT_PHDR` when a linker does not map the program headers
- **Python 3.12** (static musl, precompiled stdlib, no ssl/sqlite/ctypes) and 16 more **x11-apps** (xcalc, xlogo, oclock, ico, xgc, xmag, bitmap, xman, ...) plus the real **xclock**; build scripts in `tools/xorg/`
- RAM above 1 GB is now usable for user pages (up to what the loader reports, ~3 GB without PAE) through a `kmap` window

### Fixed
- JWM X11 menu: entries that need arguments (bitmap, xmore) now get them; ico starts in `-faces` mode; xman/xditview removed (no man pages / nroff / sample files)
- Kernel heap is now sized from the initrd (it holds a copy of the rootfs): boots with >= ~256 MB RAM, prints a clear error when RAM is too small; CI smoke test now runs QEMU with 512 MB
- tcc: default link base is now Nex user space (0x40000000) and static, so plain `tcc a.c -o a.out` produces a runnable binary
- X apps: added X locale data (`/usr/share/X11/locale`, `XLOCALEDIR`) and real Adobe 75dpi / misc iso8859-1 fonts; xmore, xclipboard and others no longer die with "no fontset found"
- Kernel heap limit raised 64 -> 192 MB: the in-RAM rootfs (now ~65 MB) no longer exhausts the heap at boot
- USB/EHCI: the qTD `token` was not `volatile`, so on real controllers the completion wait loop never saw the finished transfer (timeout in `GET_DESCRIPTOR`); data toggle is kept on HID poll errors
- xterm: shell had no `DISPLAY`; text was drawn with a 6 px font in 8 px cells (ghost cursors); answers `-version` so fastfetch no longer opens a second window
- `xfill_rect` in `xlib.h` used the `FillPoly` opcode instead of `PolyFillRectangle`

## 0.01 (first public release)

### Added
- Complete **x86_32** kernel: Linux i386 syscall subset, ELF loader, processes, VFS, pipes, signals, UNIX/TCP/UDP/ICMP
  sockets, IDE disk snapshot, framebuffer/VGA console with full ANSI/CSI support
- **x86_64** and **ARM (ARMv7-A, QEMU virt)** bring-up kernels (console, memory map/device tree, interrupts, timer)
- **Kconfig** configuration system (`make menuconfig`, `*_defconfig`, `autoconf.h`) with per-architecture build rules in `mk/`
- Network drivers: RTL8139, Intel e1000/e1000e, Realtek RTL8168/8169, AMD PCnet32, virtio-net; kernel DHCP client
- **USB**: EHCI host controller, hubs (with transaction-translator data), HID boot keyboard and mouse
- Userland from prebuilt static musl binaries: BusyBox, mksh, OpenRC, curl + mbedTLS, nano, fastfetch, `npk`
- Graphics: fbdev interface, the real **X.Org server 1.19.6 (`Xfbdev`)**, real **xeyes**, a small own X server and clients
- Verbose, time-stamped kernel log with `dmesg`; GRUB menu with USB, VGA-text and debug entries
- GRUB/VESA framebuffer with write-combining and a RAM shadow buffer (fast scrolling), VGA text fallback

### Added (desktop and terminals)
- Pseudo-terminals (`/dev/ptmx`, `/dev/pts/N`), controlling terminals, `TIOCSWINSZ`; the X terminal now runs an interactive shell on a pty
- JWM window manager, X bitmap fonts (Cyrillic included), `startx` starts server + WM + terminal
- Real-hardware diagnostics (`[sc]`, `[exec]`, `[wd]` lines, Kconfig `BOOT_TRACE`), `fbmove`/`irq0off` debug boot options

### Fixed during pre-release testing on real hardware
- **Hang after "executing /sbin/init"** on machines whose framebuffer/MMIO lies in 0x40000000-0xC0000000 (typical for Intel integrated graphics):
  device mappings are now made in a kernel-only window above 0xC0000000 (`ioremap`), because user page directories do not inherit kernel
  entries in the user range; firmware-set CR0/CR4 bits (SMEP/SMAP/UMIP/...) are cleared
- Kernel stack overflow (8 KB) in the TCP send path corrupted the kernel heap after the first connection
- Musl resolver replies were dropped because `recvmsg` did not return the sender address (no DNS)
- Conflicting write-back/write-combining mappings of video memory
- EHCI structures lacked the extended buffer pointers read by 64-bit-capable controllers
- Boot hang on machines where the 8259/PIT timer interrupt never arrives: Local APIC timer fallback, masked unused
  PIC lines, spurious-IRQ handling
- Dead X server left the console frozen: the text console is restored when the graphics owner exits

### Known limitations
See the README ("Status and limitations") and `docs/HARDWARE.md`.
