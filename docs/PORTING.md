# Architectures and porting notes

Nex is built per architecture: `make <arch>_defconfig` selects `CONFIG_ARCH_*`, the top-level `Makefile` then includes
`mk/<arch>.mk`.

## x86_32 (complete)
`kernel/` + `boot/` + `user/` + `third_party/`. Everything described in the README. The Linux i386 syscall ABI
(`int 0x80`) is implemented in `kernel/syscall.c`, networking in `kernel/net.c`/`netcall.c`/`nic.c`, USB in `kernel/usb.c`.

## x86_64 (bring-up)
`arch/x86_64/`: multiboot entry in 32-bit mode -> PAE paging (4 GB identity map, 2 MB pages) -> long mode -> `kmain`.
Has: serial + VGA console, e820 map, CPUID, IDT/ISRs, 8259 + PIT, PCI enumeration. The binary is an ELF64 converted with
`objcopy -O elf32-i386` so that QEMU `-kernel` and GRUB `multiboot` accept it.

**Missing for a full port**, roughly in order:
1. physical memory manager + 4-level paging with a higher-half kernel and a kernel heap (re-use `kernel/mem.c` ideas)
2. task switching, syscall entry via `syscall/sysret` (Linux x86_64 ABI numbers differ from i386!), ELF64 loader
3. port `kernel/{vfs,ipc,signal,sched,net,netcall,dev,disk}.c` (mostly 32-bit-clean C, but they use `uint32_t` for pointers)
4. rebuild the userland (musl x86_64) and the third-party packages
5. drivers: they only need 64-bit-safe DMA addresses (`kernel/nic.c`, `usb.c` allocate below 4 GB today)

## ARM (bring-up)
`arch/arm/`: ARMv7-A, QEMU `virt` machine (Cortex-A15). Has: PL011 console, MIDR/CPSR/SCTLR report, flattened device tree
probe (memory, model, bootargs), GICv2, generic physical timer with IRQ, exception reporting.

**Missing**: MMU/page tables, memory manager, scheduler, syscall layer (`svc`), the Linux ARM EABI userland (musl `arm`),
virtio-mmio drivers for storage/network, and real boards (the Android/ARM phones the author works on need per-SoC code).
`arm_defconfig` + `CONFIG_ARM_MACH_VIRT` is the only machine today; add machines as `choice ARM_MACHINE` entries in `Kconfig`.

## Adding an architecture
1. `config ARCH_FOO` in the architecture `choice` of `Kconfig` and an `ARCH_NAME` default
2. `configs/foo_defconfig` (`CONFIG_ARCH_FOO=y`)
3. `mk/foo.mk` defining `all:` (and optionally `run:`, `iso:`)
4. `arch/foo/` with boot code, linker script and a `kmain`; reuse `lib/kprintf_common.c` (needs `kputc`) and `lib/string_common.c`
5. a marker line printed when boot succeeds and a case in `scripts/smoke.sh` so CI covers it
