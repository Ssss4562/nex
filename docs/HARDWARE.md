# Hardware notes

Reports from real machines (please add yours via an issue or a pull request).

| machine | result |
|---|---|
| Desktop, Intel 6-series chipset (Sandy Bridge), AMD/ATI Radeon 1002:6613, Realtek RTL8168 | boots from a `dd`-written USB stick; DHCP + ping over RTL8168, PS/2 keyboard OK. EHCI HID: found a Host System Error on 64-bit-capable controllers - fixed (qTD/QH extended pointers) but **not re-tested yet** |
| HP laptop, Intel 10th-gen PCH (Comet Lake), RTL8168, NVMe | v0.01 pre-release stopped after `starting /sbin/init`: the legacy 8259/PIT timer interrupt is not delivered. Fixed in the release by a Local APIC timer fallback; **awaiting confirmation** |
| QEMU (i386, x86_64, arm virt) | reference platform, all smoke tests pass |

## Useful boot options (GRUB entry or `CONFIG_CMDLINE`)
`usb` start the EHCI/HID driver (ends BIOS PS/2 emulation of USB keyboards) - `nofb` force the VGA text console -
`irq0off` debug: mask the timer on the 8259 to test the Local APIC fallback.

## What to send with a bug report
A photo/screenshot of the **whole boot log** (it contains the `[pci]`, `[irq]`, `[net]`, `[usb]` lines), the machine model and,
for storage/USB issues, the output of `dmesg`. The log is long: take the photo at the point where the system stops.
