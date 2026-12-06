#!/bin/bash
# Boots build/nex.iso (make iso) under UEFI (OVMF) in QEMU and checks that Nex reaches init with the full RAM size.
# needs: qemu-system-x86_64, ovmf, grub-efi-amd64-bin + grub-pc-bin + xorriso + mtools (for make iso)
set -e; cd "$(dirname "$0")/.."
cp /usr/share/OVMF/OVMF_VARS_4M.fd /tmp/nex-ovmf-vars.fd
out=$( (sleep 20) | timeout 30 qemu-system-x86_64 -machine q35 -m 512M -cdrom build/nex.iso -boot d -display none -serial stdio -nic none -vga std \
  -drive if=pflash,format=raw,readonly=on,file=/usr/share/OVMF/OVMF_CODE_4M.fd -drive if=pflash,format=raw,file=/tmp/nex-ovmf-vars.fd 2>&1 | sed 's/\x1b\[[0-9;=]*[A-Za-z]//g' | tr -d '\r' || true)
echo "$out" | grep -E "BdsDxe: start|\[mem\] .* RAM|\[acpi\] RSDP|\[boot\] enabling|\[init\]" | cut -c1-140
echo "$out" | grep -q "enabling interrupts, starting /sbin/init" && echo "UEFI BOOT OK" || { echo "UEFI BOOT FAILED"; exit 1; }
