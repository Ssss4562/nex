# Nex top-level Makefile: configuration (Kconfig) + per-architecture build rules in mk/<arch>.mk
.DEFAULT_GOAL := all
PY ?= python3
KC := scripts/kconfig
export KCONFIG_CONFIG := .config
DEFCONFIGS := $(patsubst configs/%,%,$(wildcard configs/*_defconfig))
CONFIG_GOALS := menuconfig defconfig oldconfig savedefconfig help listconfigs $(DEFCONFIGS)

# first use: create .config from the default configuration
ifeq ($(wildcard .config),)
$(info Nex: no .config - using configs/x86_32_defconfig (run 'make menuconfig' to change))
$(shell $(PY) $(KC)/defconfig.py --kconfig Kconfig configs/x86_32_defconfig >/dev/null)
endif
$(shell mkdir -p include/generated; $(PY) $(KC)/genconfig.py --header-path include/generated/.autoconf.tmp Kconfig >/dev/null 2>&1; cmp -s include/generated/.autoconf.tmp include/generated/autoconf.h || cp include/generated/.autoconf.tmp include/generated/autoconf.h)
-include .config
unq = $(patsubst "%",%,$(1))
ARCH := $(call unq,$(CONFIG_ARCH_NAME))
VERSION := $(call unq,$(CONFIG_VERSION))
CMDLINE := $(call unq,$(CONFIG_CMDLINE))

.PHONY: menuconfig defconfig oldconfig savedefconfig help listconfigs $(DEFCONFIGS) distclean

menuconfig:
	@$(PY) $(KC)/menuconfig.py Kconfig
oldconfig:
	@$(PY) $(KC)/oldconfig.py Kconfig
savedefconfig:
	@$(PY) $(KC)/savedefconfig.py --kconfig Kconfig --out defconfig && echo "wrote ./defconfig"
defconfig: x86_32_defconfig
$(DEFCONFIGS):
	@$(PY) $(KC)/defconfig.py --kconfig Kconfig configs/$@
listconfigs:
	@ls configs
help:
	@echo "Nex build system"; echo "  make menuconfig        edit the configuration (arch, drivers, packages, ...)"
	@echo "  make <name>_defconfig  load configs/<name>_defconfig ($(patsubst configs/%,%,$(wildcard configs/*_defconfig)))"
	@echo "  make                   build the selected architecture ($(ARCH))"
	@echo "  make iso               x86_32: bootable ISO;  make run: boot the result in QEMU"
	@echo "  make distclean         remove build/ and .config"

distclean:
	rm -rf build .config .config.old include/generated

ifneq ($(filter-out $(CONFIG_GOALS) distclean,$(MAKECMDGOALS))$(if $(MAKECMDGOALS),,x),)
include mk/$(ARCH).mk
endif
