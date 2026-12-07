#!/usr/bin/env python3
import os, struct, sys
root, out = sys.argv[1], sys.argv[2]
ents = []
for d, dirs, files in os.walk(root):
    dirs.sort()
    for dd in list(dirs):
        if os.path.islink(os.path.join(d, dd)):
            ents.append(('/' + os.path.relpath(os.path.join(d, dd), root), 0o120777, os.readlink(os.path.join(d, dd)).encode()))
            dirs.remove(dd)
    rel = os.path.relpath(d, root)
    if rel != '.':
        ents.append(('/' + rel, 0o40755, b''))
    for f in sorted(files):
        p = os.path.join(d, f)
        if os.path.islink(p):
            ents.append(('/' + os.path.relpath(p, root), 0o120777, os.readlink(p).encode()))
            continue
        mode = 0o755 if os.access(p, os.X_OK) else 0o644
        ents.append(('/' + os.path.relpath(p, root), mode, open(p, 'rb').read()))
# optional permission manifest: lines of "path octal-mode" (setuid bits, private files); applied to files only
if len(sys.argv) > 3 and os.path.exists(sys.argv[3]):
    over = {}
    for ln in open(sys.argv[3]):
        ln = ln.split('#')[0].split()
        if len(ln) == 2: over[ln[0]] = int(ln[1], 8)
    ents = [(pth, (m & ~0o7777) | over[pth] if pth in over and (m & 0o170000) not in (0o120000,) else m, d) for pth, m, d in ents]
buf = b'NXRD' + struct.pack('<I', len(ents))
for path, mode, data in ents:
    pb = path.encode()
    buf += struct.pack('<III', len(pb), mode, len(data)) + pb + b'\0' * ((-len(pb)) % 4) + data + b'\0' * ((-len(data)) % 4)
open(out, 'wb').write(buf)
print('initrd: %d entries, %d bytes' % (len(ents), len(buf)))
