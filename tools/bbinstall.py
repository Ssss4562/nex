#!/usr/bin/env python3
# create busybox applet symlinks inside the rootfs (never overwrite an existing real file)
import os, sys
lst, root = sys.argv[1], sys.argv[2]
n = 0
for line in open(lst):
    path = line.strip()
    if not path or path == 'busybox': continue
    full = os.path.join(root, path)
    os.makedirs(os.path.dirname(full), exist_ok=True)
    if os.path.lexists(full):
        continue                # keep our own binaries/links (startx, Xnex, xterm, sh -> mksh ...)
    depth = path.count('/')
    os.symlink('../' * depth + 'bin/busybox' if depth else 'bin/busybox', full)
    n += 1
print('busybox: %d applet links' % n)
