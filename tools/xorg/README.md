# Building Xfbdev (X.Org server 1.19.6, kdrive) for Nex
Order: `build_libs.sh` (zlib, libfontenc, libxkbfile, pixman, libXfont2; sources via `apt-get source -d` from Ubuntu noble, host X11 headers + stub x11.pc for libxkbfile),
sha1.c/sha1.h -> libmd.a shim (`musl-gcc -c sha1.c; ar rcs sysroot/lib/libmd.a sha1.o; cp sha1.h sysroot/include`),
`configure_server.sh`, then patch the tree and `make_server.sh`:
 * copy `nexinput.c` to `hw/kdrive/linux/`, add `#include "nexinput.c"` before `KdOsAddInputDrivers` in `linux.c` and register `NexPointerDriver` / `NexKeyboardDriver` there;
 * in `linux.c` replace `__uid_t/__gid_t` by `uid_t/gid_t`;
 * in `include/dix-config.h` turn off `HAVE_EPOLL_CREATE1` (Nex has no epoll; ospoll falls back to poll()), delete the already built `os/ospoll.*` objects;
 * `make` with `CWARNFLAGS=-w` (old code vs. new gcc).
Result: `hw/kdrive/fbdev/Xfbdev` (static i386, linked at 0x40000000) -> `third_party/xorg/Xfbdev`.
Run: `startx` = `Xfbdev :0 -keybd nex -mouse nex -nolisten tcp -ac -nolock -retro`. xkbcomp is a shell wrapper that copies the keymap precompiled
on the host (`rootfs/usr/share/X11/xkb/compiled/default.xkm`: us+ru, Alt+Shift) - see rootfs/usr/bin/xkbcomp.
