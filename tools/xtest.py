#!/usr/bin/env python3
import socket, subprocess, time, sys, os
from PIL import Image
os.chdir('/home/claude/nex')
for f in ('/tmp/mon','/tmp/ser'):
    try: os.unlink(f)
    except: pass
q = subprocess.Popen(['qemu-system-i386','-kernel','build/nex.bin','-initrd','build/initrd.img','-m','128M','-display','none',
    '-vga','std','-nic','user,model=rtl8139','-drive','file=/tmp/nex-test.img,format=raw,if=ide','-serial','unix:/tmp/ser,server,nowait','-monitor','unix:/tmp/mon,server,nowait','-no-reboot'],
    stdout=subprocess.PIPE, stderr=subprocess.STDOUT)
time.sleep(1.5)
mon = socket.socket(socket.AF_UNIX); mon.connect('/tmp/mon'); mon.settimeout(0.5)
ser = socket.socket(socket.AF_UNIX); ser.connect('/tmp/ser'); ser.settimeout(0.3)
log = b''
def drain(s):
    global log
    try:
        while True:
            d = s.recv(65536)
            if not d: break
            log += d
    except Exception: pass
def m(cmd):
    mon.send((cmd+'\n').encode()); time.sleep(0.15); drain(mon)
def shot(name):
    m('screendump /tmp/%s.ppm' % name)
    time.sleep(0.4)
    Image.open('/tmp/%s.ppm' % name).save('/tmp/%s.png' % name)
def keys(text):
    for ch in text:
        k = {' ':'spc','\n':'ret','/':'slash','.':'dot','-':'minus','_':'shift-minus'}.get(ch, ch)
        m('sendkey '+k); 
exec(open(sys.argv[1]).read())
try: q.kill()
except: pass
pass
