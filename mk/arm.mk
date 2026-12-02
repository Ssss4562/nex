# ARM (ARMv7-A) bring-up kernel for the QEMU `virt` machine.  Cross compiler: arm-none-eabi-gcc (apt: gcc-arm-none-eabi)
CROSS ?= arm-none-eabi-
CCA=$(CROSS)gcc
CFLAGSA=-mcpu=cortex-a15 -marm -mfloat-abi=soft -std=gnu99 -O2 -Wall -Wextra -Wno-unused-parameter -ffreestanding -fno-builtin -nostdlib -fno-pic -fno-stack-protector -Iinclude
SRCAC=$(wildcard arch/arm/*.c) lib/kprintf_common.c lib/string_common.c
SRCAS=$(wildcard arch/arm/*.S)
OBJA=$(patsubst %.c,build/arm/%.o,$(SRCAC)) $(patsubst %.S,build/arm/%.o,$(SRCAS))

all: build/nex-arm.elf
$(OBJA): include/generated/autoconf.h
build/arm/%.o: %.c
	@mkdir -p $(dir $@); $(CCA) $(CFLAGSA) -c -o $@ $<
build/arm/%.o: %.S
	@mkdir -p $(dir $@); $(CCA) $(CFLAGSA) -c -o $@ $<
build/nex-arm.elf: $(OBJA) arch/arm/linker.ld
	$(CCA) $(CFLAGSA) -T arch/arm/linker.ld -o $@ $(OBJA) -lgcc
build/nex-arm.bin: build/nex-arm.elf
	$(CROSS)objcopy -O binary $< $@
run: build/nex-arm.elf
	qemu-system-arm -M virt -cpu cortex-a15 -m 128M -nographic -kernel build/nex-arm.elf
