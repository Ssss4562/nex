#include <linux/fb.h>
#include <sys/ioctl.h>
#include <sys/mman.h>
#include <fcntl.h>
#include <stdio.h>
#include <stdint.h>
#include <unistd.h>
int main(void){
  int fd=open("/dev/fb0",O_RDWR); if(fd<0){ puts("FAIL open"); return 1; }
  struct fb_var_screeninfo v; struct fb_fix_screeninfo f;
  ioctl(fd,FBIOGET_VSCREENINFO,&v); ioctl(fd,FBIOGET_FSCREENINFO,&f);
  { int rc=ioctl(fd,FBIOGET_VSCREENINFO,&v); printf("rc=%d start %ux%u virt %ux%u vram=%u\n",rc,v.xres,v.yres,v.xres_virtual,v.yres_virtual,f.smem_len); }
  v.xres=800; v.yres=600; v.xres_virtual=800; v.yres_virtual=1200; v.bits_per_pixel=32;
  int r=ioctl(fd,FBIOPUT_VSCREENINFO,&v); printf("put 800x600 virt 1200: %d\n",r);
  ioctl(fd,FBIOGET_VSCREENINFO,&v); ioctl(fd,FBIOGET_FSCREENINFO,&f);
  printf("now %ux%u virt %ux%u line=%u\n",v.xres,v.yres,v.xres_virtual,v.yres_virtual,f.line_length);
  uint32_t *p=mmap(0,f.line_length*v.yres_virtual,PROT_READ|PROT_WRITE,MAP_SHARED,fd,0);
  if(p==MAP_FAILED){ puts("FAIL mmap"); return 1; }
  for(unsigned y=0;y<600;y++) for(unsigned x=0;x<800;x++){ p[y*800+x]=0xFF0000; p[(y+600)*800+x]=0x0000FF; }
  puts("page0=red page1=blue; showing page0"); fflush(stdout); sleep(4);
  v.yoffset=600; r=ioctl(fd,FBIOPAN_DISPLAY,&v); printf("pan to page1: %d\n",r); fflush(stdout); sleep(4);
  v.xres=1600; v.yres=1200; v.xres_virtual=1600; v.yres_virtual=1200; r=ioctl(fd,FBIOPUT_VSCREENINFO,&v);
  printf("put 1600x1200: %d (4MB*... fits 16MB)\n",r);
  v.xres=20000; r=ioctl(fd,FBIOPUT_VSCREENINFO,&v); printf("put absurd size rejected: %d\n",r<0);
  puts("FB OK"); return 0; }
