# Nex

**Nex** is a small Unix-like operating system kernel written from scratch, with a Linux-compatible i386 system call
ABI, so that unmodified static **musl** programs run on it: BusyBox, mksh, OpenRC, curl, nano, fastfetch and even the
real **X.Org server** (`Xfbdev`) with real X clients.

> Status: **0.01 - experimental hobby kernel.** It boots on QEMU and on some real PCs. Expect rough edges
> (see [Status and limitations](#status-and-limitations)). Do not run it on a machine whose data you cannot lose.

## Architectures

| `ARCH` (Kconfig) | what you get | status |
|---|---|---|
| `x86_32` (i386) | the **complete system**: processes, VFS, TCP/IP, USB (EHCI), X.Org, userland | works in QEMU, tested on two real PCs |
| `x86_64` | long-mode **bring-up kernel**: serial + VGA console, memory map, CPUID, IDT, PIT, PCI scan | boots; no processes/VFS/network yet |
| `arm` (ARMv7-A, QEMU `virt`) | **bring-up kernel**: PL011 console, CPU id, device tree, GICv2 + generic timer | boots; no processes/VFS/network yet |

See [docs/PORTING.md](docs/PORTING.md) for what is and is not ported and how to continue.

## Quick start (x86_32, QEMU)

```sh
sudo apt install gcc-multilib python3 qemu-system-x86 xorriso grub-pc-bin mtools   # Debian/Ubuntu
sudo scripts/setup-musl32.sh          # one-time: 32-bit musl toolchain -> /opt/musl32
make                                   # uses configs/x86_32_defconfig the first time
make iso                               # build/nex.iso
./run.sh iso                           # boots the ISO in QEMU   (or: ./run.sh  /  ./run.sh serial)
```

Inside Nex: `help`, `fastfetch`, `nano file`, `curl https://...`, `dmesg`, and **`startx`** for the desktop (JWM + terminal; right-click or the *Nex* button opens the menu; `startx xeyes` starts a single client instead of the terminal).

> IceWM and Fluxbox are C++ programs: they need a C++ runtime built for musl (libstdc++ from glibc does not link). JWM, which is plain C, was chosen instead.

### Other architectures

```sh
make x86_64_defconfig && make && make run     # needs qemu-system-x86_64
make arm_defconfig    && make && make run     # needs gcc-arm-none-eabi, qemu-system-arm
```

## Configuration

Nex uses the Kconfig language (a vendored copy of [Kconfiglib](https://github.com/ulfalizer/Kconfiglib) in `scripts/kconfig`,
no extra packages needed):

```sh
make menuconfig            # text UI: architecture, drivers, packages, kernel parameters
make help                  # all targets
make listconfigs           # ready-made configurations in configs/
make savedefconfig         # write a minimal ./defconfig for your current .config
```

The result is `.config` plus `include/generated/autoconf.h` (`CONFIG_*` macros used by the C code). Examples of
what can be switched: NIC drivers (RTL8139, e1000/e1000e, RTL8168/8169, PCnet, virtio), DHCP, USB, console options,
kernel stack/heap sizes, built-in kernel command line, initrd embedding and every userland package.

## Writing it to a USB stick

```sh
sudo dd if=build/nex.iso of=/dev/sdX bs=4M conv=fsync     # CHECK the device name first
```

Write it with `dd` or Rufus in **DD mode**. Multi-boot tools that load the ISO themselves (e.g. Ventoy) can deliver a
damaged initrd; the default GRUB entry therefore boots `nex-full.bin`, which has the initrd linked in.
GRUB entries: default, "USB HID" (EHCI driver, see below), "nofb" (VGA text console), "initrd as module" (debug).

## What works (x86_32)

* Linux i386 syscall ABI subset, ELF loader, fork/exec/pipes/signals, UNIX and TCP/UDP/ICMP sockets, `poll`/`select`
* VFS with an in-memory root, initrd (cpio-like), snapshot persistence on an IDE disk image
* Console: GRUB/VESA framebuffer (write-combining, RAM shadow), VGA text fallback, full CSI/ANSI sequences
* Network drivers: RTL8139, Intel e1000/e1000e, Realtek RTL8168/8169, AMD PCnet32, virtio-net; DHCP client; DNS via musl
* Input: PS/2 keyboard/mouse; **USB HID keyboard/mouse over EHCI** (boot option `usb`)
* Interrupts: 8259 with a **Local APIC timer fallback** for machines where the legacy timer interrupt never arrives
* Graphics: `/dev/fb0` (fbdev ioctls), the real X.Org server `Xfbdev`, the **JWM window manager** (panel, task list, clock, menu), bitmap fonts with Cyrillic, xeyes, a terminal on a **pseudo-terminal**, plus a tiny own X server (`startx-nex`)
* Pseudo-terminals: `/dev/ptmx` + `/dev/pts/N`, controlling terminals, job control, SIGWINCH
* Userland: BusyBox, mksh, OpenRC, curl+mbedTLS, nano, fastfetch, `npk` package manager

## Status and limitations

* Single CPU, single user (root), no threads/futex, no swap.
* USB: EHCI only, polled, no hot-plug; hubs and low/full-speed devices behind a transaction translator are implemented
  but **unverified on real hardware**. xHCI (USB 3 / modern laptops) is not supported.
* Storage: only legacy IDE (PIO). No SATA/AHCI/NVMe driver, no Wi-Fi.
* The x86_64 and ARM kernels are bring-up milestones, not full ports.
* Real-hardware reports and logs are very welcome (see CONTRIBUTING.md).

## Repository layout

```
arch/x86_64, arch/arm   bring-up kernels      kernel/   x86_32 kernel (core, drivers, net, usb)
lib/                    shared freestanding code   user/  tiny libc, init, shell, own X server and clients
mk/<arch>.mk            per-architecture build rules   Kconfig, configs/   configuration
rootfs/                 files copied into the initrd   third_party/   prebuilt static binaries (see THIRD_PARTY.md)
tools/                  build/test helpers (xorg/ has the X.Org build recipe)   scripts/   setup, smoke test, kconfig
docs/                   porting and hardware notes
```

## License

Nex's own code is MIT licensed ([LICENSE](LICENSE)). Prebuilt programs in `third_party/` have their own licenses
(GPL-2.0 BusyBox, GPL-3.0 nano, MIT/X11 X.Org, ...): see [THIRD_PARTY.md](THIRD_PARTY.md) for versions, licenses and
how to obtain the corresponding source (`scripts/fetch-sources.sh`).
