#!/usr/bin/env python3
# Trim the staged OpenRC install into third_party/openrc (dedupe identical binaries via symlinks)
import os, sys, shutil, hashlib
src, dst = sys.argv[1], sys.argv[2]
shutil.rmtree(dst, ignore_errors=True); os.makedirs(dst)
keep = ['sbin', 'bin', 'libexec', 'etc/rc.conf', 'etc/conf.d', 'etc/init.d', 'etc/local.d', 'etc/sysctl.d', 'share/openrc']
seen = {}
def copy_tree(rel):
    s = os.path.join(src, rel); d = os.path.join(dst, rel)
    if os.path.islink(s):
        os.makedirs(os.path.dirname(d), exist_ok=True); os.symlink(os.readlink(s), d); return
    if os.path.isdir(s):
        os.makedirs(d, exist_ok=True)
        for n in sorted(os.listdir(s)): copy_tree(os.path.join(rel, n))
    else:
        os.makedirs(os.path.dirname(d), exist_ok=True)
        data = open(s, "rb").read()
        h = hashlib.md5(data).hexdigest()
        big = len(data) > 20000
        if big and h in seen:
            tgt = os.path.relpath(os.path.join(dst, seen[h]), os.path.dirname(d))
            os.symlink(tgt, d)
        else:
            shutil.copy2(s, d)
            if big: seen[h] = rel
for k in keep: copy_tree(k)
total = sum(os.path.getsize(os.path.join(r, f)) for r, _, fs in os.walk(dst) for f in fs if not os.path.islink(os.path.join(r, f)))
print('openrc packed: %d KB' % (total // 1024))
