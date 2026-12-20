CC=gcc
CFLAGS=-m32 -std=gnu99 -O2 -Wall -Wextra -Wno-unused-parameter -ffreestanding -fno-stack-protector -fno-pic -fno-pie -fno-builtin-printf -mno-sse -mno-mmx -Iinclude -fcf-protection=none -fno-asynchronous-unwind-tables
KSRC=$(wildcard kernel/*.c)
ACSRC=$(wildcard third_party/acpica/components/*/*.c)
ACOBJ=$(patsubst %.c,build/%.o,$(ACSRC))
KOBJ=$(patsubst %.c,build/%.o,$(KSRC)) $(ACOBJ) build/boot/boot.o build/boot/isr.o
# ACPICA (AML interpreter), third-party code: built with its own include path and without our warning flags
$(ACOBJ): CFLAGS += -D__NEX__ -Ithird_party/acpica/include -w
build/kernel/acpi_osl.o build/kernel/acpi_aml.o: CFLAGS += -D__NEX__ -Ithird_party/acpica/include

all: build/nex.bin

build/%.o: %.c include/kernel.h include/generated/autoconf.h
	@mkdir -p $(dir $@)
	$(CC) $(CFLAGS) -c -o $@ $<
build/%.o: %.S
	@mkdir -p $(dir $@)
	$(CC) -m32 -c -o $@ $<
$(KOBJ): include/generated/autoconf.h
# Two-pass link: the first pass has no symbol table, `nm` of it feeds tools/mkksyms.py, the second pass adds the table (it only
# contributes .rodata, so the code addresses are the same in both). The panic/oops backtrace uses it to print function names.
build/nex0.bin: $(KOBJ) linker.ld
	ld -m elf_i386 -T linker.ld -z noexecstack -o $@ $(KOBJ)
build/ksyms.c: build/nex0.bin tools/mkksyms.py
	nm -n build/nex0.bin > build/nex0.nm
	python3 tools/mkksyms.py build/nex0.nm > $@
build/ksyms.o: build/ksyms.c
	$(CC) -m32 -ffreestanding -fno-pic -fno-pie -O1 -c -o $@ $<
build/nex.bin: $(KOBJ) build/ksyms.o linker.ld
	ld -m elf_i386 -T linker.ld -z noexecstack -o $@ $(KOBJ) build/ksyms.o
build/initrd_blob.o: build/initrd.img
	ld -m elf_i386 -r -b binary -o $@ build/initrd.img
# kernel with the initrd linked in: no boot-loader module needed (works around loaders such as Ventoy that deliver the module damaged)
build/nex-full.bin: $(KOBJ) build/ksyms.o build/initrd_blob.o linker.ld
	ld -m elf_i386 -T linker.ld -z noexecstack -o $@ $(KOBJ) build/ksyms.o build/initrd_blob.o
clean:
	rm -rf build

# ---------------- userland ----------------
UCFLAGS=-Iinclude -m32 -std=gnu99 -O2 -Wall -Wno-unused-parameter -ffreestanding -fno-stack-protector -fno-pic -fno-pie -fcf-protection=none -fno-asynchronous-unwind-tables -fno-builtin -mno-sse -mno-sse2 -mno-mmx -mfpmath=387 -Iuser/lib
TOOLS=
UBIN=build/ubin
ULIB=build/user/libc.o build/user/crt0.o

build/user/libc.o: user/lib/libc.c user/lib/nx.h
	@mkdir -p build/user; $(CC) $(UCFLAGS) -c -o $@ $<
build/user/crt0.o: user/lib/crt0.S
	@mkdir -p build/user; $(CC) -m32 -c -o $@ $<
define ULINK
	ld -m elf_i386 -T user/user.ld -z noexecstack -o $@ $(ULIB) $<
endef
build/user/%.o: user/%.c user/lib/nx.h
	@mkdir -p build/user; $(CC) $(UCFLAGS) -c -o $@ $<
$(UBIN)/init: build/user/init.o $(ULIB)
	@mkdir -p $(UBIN); $(ULINK)
$(UBIN)/sh: build/user/sh.o $(ULIB)
	@mkdir -p $(UBIN); $(ULINK)
build/user/tool_%.o: user/tools.c user/lib/nx.h
	@mkdir -p build/user; $(CC) $(UCFLAGS) -DTOOL_$* -c -o $@ $<
$(UBIN)/%: build/user/tool_%.o $(ULIB)
	@mkdir -p $(UBIN); $(ULINK)

$(UBIN)/Xnex: build/user/xserver.o $(ULIB)
	@mkdir -p $(UBIN); $(ULINK)
MUSLCC=/opt/musl32/bin/musl-gcc -static -O2 -Wl,-Ttext-segment=0x40000000 -Wl,-z,norelro -fno-pie -no-pie -fcf-protection=none -mno-sse -mno-sse2 -mno-mmx -mfpmath=387 -fno-stack-protector
$(UBIN)/musl-hello: user/musl/hello.c
	@mkdir -p $(UBIN); $(MUSLCC) -o $@ $<
$(UBIN)/nexinit: user/musl/nexinit.c
	@mkdir -p $(UBIN); $(MUSLCC) -o $@ $<
$(UBIN)/nettest: user/musl/nettest.c
	@mkdir -p $(UBIN); $(MUSLCC) -o $@ $<
$(UBIN)/memtest: user/musl/memtest.c
	@mkdir -p $(UBIN); $(MUSLCC) -o $@ $<
$(UBIN)/usertool: user/musl/usertool.c
	@mkdir -p $(UBIN); $(MUSLCC) -o $@ $<
XCLIENTS=xterm xedit
ifneq ($(CONFIG_PKG_XCLOCK),y)
XCLIENTS+=xclock
endif
$(UBIN)/%: build/user/%.o $(ULIB)
	@mkdir -p $(UBIN); $(ULINK)
build/user/xterm.o build/user/xclock.o build/user/xedit.o build/user/nxwall.o build/user/nxpanel.o build/user/nxdesk.o build/user/nxsettings.o build/user/nxwarp.o build/user/nxstack.o build/user/nxpos.o: user/lib/xlib.h user/lib/nxconf.h
EXTRABINS=$(UBIN)/nexinit $(UBIN)/nettest $(UBIN)/memtest $(UBIN)/musl-hello $(UBIN)/Xnex $(UBIN)/nxwall $(UBIN)/nxpanel $(UBIN)/nxdesk $(UBIN)/nxsettings $(UBIN)/nxwarp $(UBIN)/nxstack $(UBIN)/nxpos $(addprefix $(UBIN)/,$(XCLIENTS))
USERBINS=$(UBIN)/init $(UBIN)/sh $(addprefix $(UBIN)/,$(TOOLS)) $(EXTRABINS)

# ---- userland packages selected in Kconfig ----
PKG_DEPS=
PKG_CMDS=
PKG_RM=
define PKG_ADD
PKG_DEPS+=$(1)
PKG_CMDS+=cp $(1) build/rootfs/$(2); chmod 755 build/rootfs/$(2);
endef
ifeq ($(CONFIG_PKG_NET_TOOLS),y)
$(eval $(call PKG_ADD,third_party/curl/curl,usr/bin/curl))
else
PKG_RM+=build/rootfs/usr/bin/wget
endif
ifeq ($(CONFIG_PKG_NMAP),y)
$(eval $(call PKG_ADD,third_party/nmap/nmap,usr/bin/nmap))
PKG_CMDS+=mkdir -p build/rootfs/usr/local/share/nmap; cp third_party/nmap/data/* build/rootfs/usr/local/share/nmap/;
endif
ifeq ($(CONFIG_PKG_NGINX),y)
$(eval $(call PKG_ADD,third_party/nginx/nginx,usr/sbin/nginx))
PKG_CMDS+=mkdir -p build/rootfs/var/log/nginx build/rootfs/var/lib/nginx;
else
PKG_RM+=build/rootfs/etc/nginx build/rootfs/usr/share/nginx
endif
ifeq ($(CONFIG_PKG_DOAS),y)
$(eval $(call PKG_ADD,third_party/doas/doas,usr/bin/doas))
else
PKG_RM+=build/rootfs/etc/doas.conf
endif
ifeq ($(CONFIG_PKG_HTOP),y)
$(eval $(call PKG_ADD,third_party/htop/htop,usr/bin/htop))
endif
ifeq ($(CONFIG_PKG_NANO),y)
$(eval $(call PKG_ADD,third_party/nano/nano,usr/bin/nano))
else
PKG_RM+=build/rootfs/etc/nanorc
endif
ifeq ($(CONFIG_PKG_FASTFETCH),y)
$(eval $(call PKG_ADD,third_party/fastfetch/fastfetch,usr/bin/fastfetch))
endif
ifeq ($(CONFIG_PKG_XORG),y)
$(eval $(call PKG_ADD,third_party/xorg/Xfbdev,usr/bin/Xfbdev))
else
PKG_RM+=build/rootfs/usr/bin/startx build/rootfs/usr/bin/xkbcomp build/rootfs/usr/share/X11 build/rootfs/etc/system.jwmrc build/rootfs/usr/share/fonts
endif
ifeq ($(CONFIG_PKG_WM),y)
$(eval $(call PKG_ADD,third_party/xorg/jwm,usr/bin/jwm))
else
PKG_RM+=build/rootfs/etc/system.jwmrc build/rootfs/usr/share/fonts
endif
ifeq ($(CONFIG_PKG_XAPPS),y)
PKG_DEPS+=third_party/xorg/xapps/xcalc
PKG_CMDS+=mkdir -p build/rootfs/usr/share/X11/app-defaults; for f in third_party/xorg/xapps/*; do [ -f $$f ] && cp $$f build/rootfs/usr/bin/; done; cp third_party/xorg/xapps/app-defaults/* build/rootfs/usr/share/X11/app-defaults/;
endif
ifeq ($(CONFIG_PKG_PYTHON),y)
PKG_DEPS+=third_party/python/usr/bin/python3.12
PKG_CMDS+=cp -a third_party/python/usr/. build/rootfs/usr/;
endif
ifeq ($(CONFIG_PKG_CXXDEMO),y)
$(eval $(call PKG_ADD,third_party/cxx/cxx-demo,usr/bin/cxx-demo))
endif
ifeq ($(CONFIG_PKG_MPG123),y)
$(eval $(call PKG_ADD,third_party/mpg123/mpg123,usr/bin/mpg123))
endif
ifeq ($(CONFIG_PKG_OKSH),y)
$(eval $(call PKG_ADD,third_party/oksh/oksh,usr/bin/oksh))
endif
ifeq ($(CONFIG_PKG_TCC),y)
PKG_DEPS+=third_party/tcc/usr/bin/tcc third_party/tcc/usr/lib/libc.a
PKG_CMDS+=cp -a third_party/tcc/usr/. build/rootfs/usr/;
endif
ifeq ($(CONFIG_PKG_XCLOCK),y)
$(eval $(call PKG_ADD,third_party/xorg/xclock,usr/bin/xclock))
endif
ifeq ($(CONFIG_PKG_XEYES),y)
$(eval $(call PKG_ADD,third_party/xorg/xeyes,usr/bin/xeyes))
endif
ifneq ($(CONFIG_PKG_XNEX),y)
PKG_RM+=build/rootfs/usr/bin/startx-nex
endif
ifneq ($(CONFIG_PKG_NPK),y)
PKG_RM+=build/rootfs/usr/bin/npk
endif
ifeq ($(CONFIG_PKG_DEBUG_TOOLS),y)
PKG_DEPS+=build/debug/udptest build/debug/gaitest build/debug/pttest
PKG_CMDS+=cp build/debug/udptest build/debug/gaitest build/debug/pttest build/rootfs/usr/bin/;
endif
build/debug/%: tools/debug/%.c
	@mkdir -p build/debug; $(MUSLCC) -o $@ $<

# the initrd contents depend on the package selection
build/initrd.img: .config rootfs-modes.txt
build/initrd.img: $(PKG_DEPS) $(USERBINS) $(UBIN)/usertool $(shell find rootfs -type f) tools/mkinitrd.py third_party/busybox/busybox third_party/mksh/mksh third_party/openrc/sbin/openrc tools/bbinstall.py tools/mkrunlevels.sh
	rm -rf build/rootfs; mkdir -p build/rootfs/bin build/rootfs/sbin build/rootfs/usr/bin build/rootfs/usr/sbin build/rootfs/root build/rootfs/tmp
	cp $(USERBINS) build/rootfs/bin/
	cp $(UBIN)/nexinit build/rootfs/sbin/init
	cp $(UBIN)/usertool build/rootfs/usr/sbin/usertool
	for t in useradd usermod userdel groupadd groupmod groupdel chage; do ln -sf usertool build/rootfs/usr/sbin/$$t; done
	cp -a third_party/openrc/. build/rootfs/
	cp -a rootfs/. build/rootfs/
	sh tools/mkrunlevels.sh build/rootfs
	cp third_party/busybox/busybox build/rootfs/bin/busybox; chmod 755 build/rootfs/bin/busybox
	cp third_party/mksh/mksh build/rootfs/bin/mksh; chmod 755 build/rootfs/bin/mksh
	$(PKG_CMDS)
	rm -rf $(PKG_RM)
	mv build/rootfs/bin/sh build/rootfs/bin/nxsh; ln -s mksh build/rootfs/bin/sh; ln -s busybox build/rootfs/bin/ash
	chmod +x build/rootfs/usr/bin/* 2>/dev/null || true
	python3 tools/bbinstall.py third_party/busybox/applets.txt build/rootfs
	python3 tools/mkinitrd.py build/rootfs $@ rootfs-modes.txt

all: build/initrd.img

iso: build/nex.bin $(if $(filter y,$(CONFIG_EMBED_INITRD)),build/nex-full.bin) build/initrd.img
	rm -rf build/iso; mkdir -p build/iso/boot/grub
	cp build/nex.bin build/initrd.img build/iso/boot/
	$(if $(filter y,$(CONFIG_EMBED_INITRD)),cp build/nex-full.bin build/iso/boot/)
	sh scripts/mkgrubcfg.sh "$(VERSION)" "$(CONFIG_EMBED_INITRD)" "$(CONFIG_USB_EHCI)" "$(CONFIG_VGA_TEXT_FALLBACK)" "$(CMDLINE)" > build/iso/boot/grub/grub.cfg
	grub-mkrescue -o build/nex.iso build/iso
