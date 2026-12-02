# Nex 0.01

First public release of Nex, a small Unix-like kernel with a Linux i386 ABI so that static musl programs (BusyBox, mksh,
OpenRC, curl, nano, fastfetch, the real X.Org server and xeyes) run on it.

**Downloads**
- `nex-v0.01-x86_32.iso` - the complete system (boot it in QEMU or write it to a USB stick with `dd`/Rufus DD mode)
- `nex-v0.01-x86_64.multiboot` - x86_64 long-mode bring-up kernel (`qemu-system-x86_64 -kernel ...`)
- `nex-v0.01-arm-virt.elf` - ARMv7 bring-up kernel (`qemu-system-arm -M virt -cpu cortex-a15 -nographic -kernel ...`)
- `SHA256SUMS`, and the source tarball

**Highlights**: Kconfig configuration system (`make menuconfig`), Local APIC timer fallback for modern laptops, EHCI USB HID,
five network drivers + DHCP + DNS, framebuffer console with write-combining, real X.Org.

**Please test on real hardware** and report with the *Hardware report* issue template (include a photo of the boot log).
Known limitations are listed in the README. Nex's code is MIT licensed; third-party programs keep their licenses (THIRD_PARTY.md).
