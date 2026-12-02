import subprocess, time, socket, sys, os
mode, cmds, shots = sys.argv[1], sys.argv[2].split('|||'), sys.argv[3]
sock='/tmp/qmon.sock'
if os.path.exists(sock): os.remove(sock)
args=['qemu-system-i386','-m','128M','-display','none','-vga','std','-nic','user,model=rtl8139','-drive','file=/tmp/t.img,format=raw,if=ide','-serial','stdio','-monitor','unix:%s,server,nowait'%sock,'-no-reboot']
if mode=='iso': args+=['-cdrom','build/nex.iso']
else: args+=['-kernel','build/nex.bin','-initrd','build/initrd.img']
p=subprocess.Popen(args,stdin=subprocess.PIPE,stdout=subprocess.PIPE,stderr=subprocess.STDOUT)
time.sleep(1)
m=socket.socket(socket.AF_UNIX); m.connect(sock); m.recv(4096)
def shot(n):
    m.send(('screendump %s/%s.ppm\n'%(shots,n)).encode()); time.sleep(1); m.recv(4096)
os.makedirs(shots,exist_ok=True)
time.sleep(30)
shot('boot')
for i,c in enumerate(cmds):
    if c.startswith('KEY:'):
        m.send(('sendkey %s\n'%c[4:]).encode()); time.sleep(0.5); m.recv(4096); continue
    if c.startswith('SHOT:'): shot(c[5:]); continue
    if c.startswith('WAIT:'): time.sleep(float(c[5:])); continue
    if c.startswith('RAW:'):
        p.stdin.write(c[4:].encode().decode('unicode_escape').encode()); p.stdin.flush(); time.sleep(1.2); continue
    p.stdin.write((c+'\n').encode()); p.stdin.flush(); time.sleep(2.5)
m.send(b'quit\n'); time.sleep(1)
try: p.terminate()
except: pass
