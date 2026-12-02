# Contributing to Nex

Thanks for helping! Nex is a hobby kernel; small, focused changes with a clear test are the easiest to merge.

## Build and test
```sh
sudo scripts/setup-musl32.sh                 # x86_32 userland toolchain (one time)
make x86_32_defconfig && make                # or x86_64_defconfig / arm_defconfig
scripts/smoke.sh x86_32                      # boots in QEMU, exits 0 if the system came up
scripts/smoke.sh x86_64 ; scripts/smoke.sh arm
```
CI runs the same smoke tests (`.github/workflows/ci.yml`).

## Guidelines
* Keep configurable features behind a Kconfig symbol (`Kconfig`, `include/generated/autoconf.h`); the default config must keep booting.
* New driver: add a `CONFIG_*` option, log what it finds with `klogf("[tag] ...")`, and say in the pull request how you tested it
  (QEMU device or real hardware). Mark untested code as untested in `docs/HARDWARE.md`.
* DMA memory: allocate with the 32-byte/4 KB alignment the device needs; mind that qTD/QH-like structures may have extra
  fields on 64-bit-capable controllers - read the spec, QEMU is more forgiving than real silicon.
* Kernel stacks are 16 KB: do not put large buffers on them.
* Third-party binaries go to `third_party/` with their build recipe in `tools/` and an entry in `THIRD_PARTY.md` (license + source).
* Code style: C99, 4 spaces, short comments that explain *why*.

## Reporting bugs
Use the issue templates. For boot problems attach a photo of the boot log (see `docs/HARDWARE.md`).

## License
By contributing you agree that your contribution is licensed under the MIT license of the project.
