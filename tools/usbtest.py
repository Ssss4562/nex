import subprocess, time, socket, os, sys
sock='/tmp/qmon_usb.sock'
if os.path.exists(sock): os.remove(sock)
extra=sys.argv[1].split() if len(sys.argv)>1 else []
args=['qemu-system-i386','-m','128M','-display','none','-vga','std','-nic','user,model=e1000','-serial','stdio','-monitor','unix:%s,server,nowait'%sock,'-no-reboot',
 '-machine','pc,i8042=off','-kernel','build/nex.bin','-initrd','build/initrd.img','-append','usb']+extra
p=subprocess.Popen(args,stdin=subprocess.PIPE,stdout=open('/tmp/usb_ser.log','wb'),stderr=subprocess.STDOUT)
time.sleep(8)
m=socket.socket(socket.AF_UNIX); m.connect(sock); m.recv(4096)
time.sleep(35)
def key(k): m.send(('sendkey %s\n'%k).encode()); time.sleep(0.4); m.recv(4096)
for k in ['l','s','ret']: key(k)
time.sleep(3)
m.send(b'mouse_move 40 30\n'); time.sleep(0.5)
m.send(b'screendump /tmp/usb1.ppm\n'); time.sleep(1)
m.send(b'quit\n'); time.sleep(1)
p.terminate()
