/* Display driver for the Bochs/QEMU "standard VGA" family (QEMU -vga std, VirtualBox VBoxVGA, Bochs): the VBE "dispi" interface
   on I/O ports 0x1CE/0x1CF. Gives run-time mode setting (any size the video memory allows), a virtual screen taller than the
   visible one with panning (page flipping for the X server), and reports the video memory size. On other hardware the
   firmware/GRUB linear framebuffer is used unchanged (gpu_present() == 0, mode changes are refused).                      */
#include "kernel.h"

#define DISPI_INDEX 0x1CE
#define DISPI_DATA  0x1CF
enum { D_ID, D_XRES, D_YRES, D_BPP, D_ENABLE, D_BANK, D_VIRT_W, D_VIRT_H, D_X_OFF, D_Y_OFF, D_VRAM64K };
#define D_ENABLED 0x01
#define D_LFB     0x40
#define D_NOCLEAR 0x80

static int present; static uint32_t vram, virt_h, yoff, bar;
static uint16_t rd(int i){ outw(DISPI_INDEX,i); return inw(DISPI_DATA); }
static void wr(int i, uint16_t v){ outw(DISPI_INDEX,i); outw(DISPI_DATA,v); }

int gpu_present(void){ return present; }
uint32_t gpu_vram(void){ return vram; }
uint32_t gpu_virtual_height(void){ return present?virt_h:fbi.height; }
uint32_t gpu_yoffset(void){ return yoff; }

/* set a 32 bpp mode; vh = virtual height (>= h) for page flipping. The video memory content is cleared. */
int gpu_set_mode(uint32_t w, uint32_t h, uint32_t vh){
    if (!present) return -ENOSYS;
    if (!vh || vh<h) vh=h;
    if (w<320 || h<200 || w>4096 || h>4096 || (w&7)) return -EINVAL;
    if ((uint64_t)w*4*vh > vram) { vh=h; if ((uint64_t)w*4*h > vram) return -ENOSPC; }
    wr(D_ENABLE,0);
    wr(D_BPP,32); wr(D_XRES,(uint16_t)w); wr(D_YRES,(uint16_t)h);
    wr(D_VIRT_W,(uint16_t)w); wr(D_VIRT_H,(uint16_t)vh);
    wr(D_X_OFF,0); wr(D_Y_OFF,0);
    wr(D_ENABLE,D_ENABLED|D_LFB);
    if (rd(D_XRES)!=w || rd(D_YRES)!=h) return -EINVAL;     /* the device refused the mode */
    virt_h=vh; yoff=0;
    fbi.width=w; fbi.height=h; fbi.pitch=w*4; fbi.bpp=32;
    console_mode_changed();
    return 0;
}
int gpu_pan(uint32_t y){
    if (!present) return -ENOSYS;
    if (y+fbi.height>virt_h) return -EINVAL;
    wr(D_Y_OFF,(uint16_t)y); yoff=y; return 0;
}

void gpu_init(const char *cmdline){
    uint32_t b=0; if (!pci_find(3,0,&b)) return;
    for (int i=0;i<pci_ndevs;i++){ struct pcidev *p=&pci_devs[i];
        if ((p->cls>>24)==3 && !((p->vid==0x1234&&p->did==0x1111) || (p->vid==0x80EE&&p->did==0xBEEF) || (p->vid==0x1234&&p->did==0xBEEF))) return; }
    uint16_t id=rd(D_ID); if (id<0xB0C0 || id>0xB0CF) return;
    bar=b&~0xFu;
    uint32_t v64=rd(D_VRAM64K); vram=v64?v64*65536u:8u<<20;
    if (vram>(16u<<20)) vram=16u<<20;                           /* the kernel maps a 16 MB window */
    present=1; virt_h=fbi.height; yoff=0;
    klogf("[gpu] Bochs/QEMU VBE (dispi %04x), video memory %u KB, mode switching + page flipping available\n",id,vram>>10);
    /* video=WxH on the kernel command line */
    for (const char *s=cmdline; s && *s; s++){
        if ((s==cmdline||s[-1]==' ') && !strncmp(s,"video=",6)){
            uint32_t w=0,h=0; const char *q=s+6; while(*q>='0'&&*q<='9') w=w*10+(*q++-'0');
            if (*q=='x'){ q++; while(*q>='0'&&*q<='9') h=h*10+(*q++-'0'); }
            if (w && h){ if (gpu_set_mode(w,h,h)==0) klogf("[gpu] video=%ux%u set\n",w,h); else klogf("[gpu] video=%ux%u refused\n",w,h); }
            break;
        }
    }
}
