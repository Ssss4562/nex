#!/usr/bin/env python3
# Build an npk repository from packages/<name>/{PKGINFO,files/}: python3 tools/mkrepo.py packages repo
import os, sys, tarfile, hashlib, io
src, out = sys.argv[1], sys.argv[2]
os.makedirs(out, exist_ok=True)
lines = []
for name in sorted(os.listdir(src)):
    d = os.path.join(src, name)
    pi = os.path.join(d, 'PKGINFO')
    if not os.path.isfile(pi): continue
    info = dict(l.strip().split('=', 1) for l in open(pi) if '=' in l)
    fn = '%s-%s.npk' % (info['name'], info['version'])
    path = os.path.join(out, fn)
    def filt(ti):
        ti.uid = ti.gid = 0; ti.uname = ti.gname = 'root'; return ti
    with tarfile.open(path, 'w:gz', format=tarfile.GNU_FORMAT) as tf:
        tf.add(pi, arcname='.PKGINFO', filter=filt)
        for h in ('post-install', 'pre-remove'):
            if os.path.isfile(os.path.join(d, h)): tf.add(os.path.join(d, h), arcname='.' + h, filter=filt)
        files = os.path.join(d, 'files')
        if os.path.isdir(files):
            for root, dirs, fs in os.walk(files):
                dirs.sort()
                for f in sorted(fs) + dirs:
                    p = os.path.join(root, f)
                    tf.add(p, arcname=os.path.relpath(p, files), recursive=False, filter=filt)
    data = open(path, 'rb').read()
    lines.append('%s|%s|%s|%s|%d|%s|%s' % (info['name'], info['version'], fn, hashlib.sha256(data).hexdigest(), len(data), info.get('depends', ''), info.get('description', '')))
open(os.path.join(out, 'npk-index'), 'w').write('\n'.join(lines) + '\n')
print('repo: %d packages -> %s' % (len(lines), out))
