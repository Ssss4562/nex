# x86_64 bring-up kernel (long mode). Boots with GRUB/multiboot or `qemu-system-x86_64 -kernel build/nex64.bin`.
CC64=gcc
CFLAGS64=-m64 -std=gnu99 -O2 -Wall -Wextra -Wno-unused-parameter -ffreestanding -fno-builtin -nostdlib -mno-red-zone -mno-sse -mno-mmx -mno-sse2 -fno-pic -fno-pie -fno-stack-protector -fcf-protection=none -fno-asynchronous-unwind-tables -mcmodel=small -Iinclude
SRC64C=$(wildcard arch/x86_64/*.c) lib/kprintf_common.c lib/string_common.c
SRC64S=$(wildcard arch/x86_64/*.S)
OBJ64=$(patsubst %.c,build/x86_64/%.o,$(SRC64C)) $(patsubst %.S,build/x86_64/%.o,$(SRC64S))

all: build/nex64.bin
$(OBJ64): include/generated/autoconf.h
build/x86_64/%.o: %.c
	@mkdir -p $(dir $@); $(CC64) $(CFLAGS64) -c -o $@ $<
build/x86_64/%.o: %.S
	@mkdir -p $(dir $@); $(CC64) $(CFLAGS64) -c -o $@ $<
build/nex64.elf: $(OBJ64) arch/x86_64/linker.ld
	ld -m elf_x86_64 -nostdlib -z max-page-size=4096 -T arch/x86_64/linker.ld -o $@ $(OBJ64)
# multiboot loaders (QEMU -kernel, GRUB's 'multiboot') want an ELF32 container; the code inside is still 64-bit
build/nex64.bin: build/nex64.elf
	objcopy -O elf32-i386 $< $@
iso: build/nex64.bin
	rm -rf build/iso64; mkdir -p build/iso64/boot/grub; cp build/nex64.bin build/iso64/boot/
	printf 'set timeout=3\nmenuentry "Nex $(VERSION) x86_64" {\n multiboot /boot/nex64.bin $(CMDLINE)\n boot\n}\n' > build/iso64/boot/grub/grub.cfg
	grub-mkrescue -o build/nex64.iso build/iso64
run: build/nex64.bin
	qemu-system-x86_64 -kernel build/nex64.bin -m 256M -display none -serial stdio -no-reboot
