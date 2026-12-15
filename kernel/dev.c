#include "kernel.h"
#include "font8x16.h"

/* ---------- serial ---------- */
#define COM1 0x3F8
void tty_input_serial(char c);
static void serial_irq(struct regs *r){ (void)r; while (inb(COM1+5)&1) tty_input_serial((char)inb(COM1)); }
void serial_init(void){
    outb(COM1+1,0); outb(COM1+3,0x80); outb(COM1,1); outb(COM1+1,0);
    outb(COM1+3,3); outb(COM1+2,0xC7); outb(COM1+4,0x0B);
}
void serial_putc(char c){
    if (c=='\n'){ serial_putc('\r'); }
    for (int i=0;i<10000 && !(inb(COM1+5)&0x20);i++);
    outb(COM1,c);
}
static void serial_enable_irq(void){ outb(COM1+1,1); irq_install(4,serial_irq); }

/* ---------- PCI ---------- */
struct pcidev pci_devs[PCI_MAX]; int pci_ndevs;
uint32_t pci_read(int b,int d,int f,int o){
    outl(0xCF8,0x80000000u|((uint32_t)b<<16)|(d<<11)|(f<<8)|(o&0xFC)); return inl(0xCFC);
}
void pci_write(int b,int d,int f,int o,uint32_t v){
    outl(0xCF8,0x80000000u|((uint32_t)b<<16)|(d<<11)|(f<<8)|(o&0xFC)); outl(0xCFC,v);
}
/* Silent enumeration of ALL buses (real machines put NICs/GPUs behind PCIe bridges on bus >0). */
void pci_probe(void){
    pci_ndevs=0;
    for (int b=0;b<256;b++) for (int d=0;d<32;d++){
        if ((pci_read(b,d,0,0)&0xFFFF)==0xFFFF) continue;
        int mf=(pci_read(b,d,0,0xC)>>16)&0x80;
        for (int f=0;f<(mf?8:1);f++){
            uint32_t id=pci_read(b,d,f,0); if ((id&0xFFFF)==0xFFFF) continue;
            if (pci_ndevs>=PCI_MAX) return;
            struct pcidev *p=&pci_devs[pci_ndevs++];
            p->bus=b; p->dev=d; p->fn=f; p->vid=id&0xFFFF; p->did=id>>16;
            p->cls=pci_read(b,d,f,8); p->hdr=(pci_read(b,d,f,0xC)>>16)&0x7F;
            for (int i=0;i<6;i++) p->bar[i]=(p->hdr==0)?pci_read(b,d,f,0x10+i*4):0;
            p->irq=pci_read(b,d,f,0x3C)&0xFF;
        }
    }
}
static const char *pci_vendor(uint16_t v){
    switch (v){
    case 0x8086: return "Intel"; case 0x10EC: return "Realtek"; case 0x1022: return "AMD"; case 0x1002: return "AMD/ATI";
    case 0x10DE: return "NVIDIA"; case 0x14E4: return "Broadcom"; case 0x168C: return "Qualcomm Atheros"; case 0x1969: return "Atheros";
    case 0x1AF4: return "Red Hat (virtio)"; case 0x1234: return "QEMU/Bochs"; case 0x15AD: return "VMware"; case 0x80EE: return "VirtualBox";
    case 0x1106: return "VIA"; case 0x10B7: return "3Com"; case 0x1B21: return "ASMedia"; case 0x1180: return "Ricoh"; case 0x197B: return "JMicron";
    case 0x11AB: return "Marvell"; case 0x1B4B: return "Marvell"; case 0x13F6: return "C-Media"; case 0x1039: return "SiS"; default: return "?";
    }
}
static const char *pci_class_name(uint32_t cl){
    uint8_t c=cl>>24, s=(cl>>16)&0xFF;
    switch (c){
    case 0: return s==1?"VGA-compatible device":"Unclassified";
    case 1: return s==1?"IDE controller":s==6?"SATA controller":s==8?"NVMe controller":s==0?"SCSI controller":s==5?"ATA controller":"Storage controller";
    case 2: return s==0?"Ethernet controller":s==0x80?"Network controller":"Network controller";
    case 3: return s==0?"VGA controller":"Display controller";
    case 4: return s==1?"Multimedia audio":s==3?"Audio device":"Multimedia controller";
    case 5: return "Memory controller";
    case 6: return s==0?"Host bridge":s==1?"ISA bridge":s==4?"PCI bridge":s==0x80?"Bridge":"Bridge";
    case 7: return "Communication controller"; case 8: return "System peripheral"; case 9: return "Input device";
    case 0xC: return s==3?"USB controller":s==5?"SMBus":s==0x80?"Serial bus controller":"Serial bus controller";
    case 0xD: return "Wireless controller"; default: return "Device";
    }
}
void pci_scan(void){
    int nbus=0, last=-1;
    for (int i=0;i<pci_ndevs;i++){
        struct pcidev *p=&pci_devs[i]; if (p->bus!=last){ nbus++; last=p->bus; }
        klogf("[pci] %02x:%02x.%d %04x:%04x %s: %s  rev %02x irq %d\n",p->bus,p->dev,p->fn,p->vid,p->did,
              pci_class_name(p->cls),pci_vendor(p->vid),p->cls&0xFF,p->irq==0xFF?0:p->irq);
        for (int k=0;k<6;k++){ uint32_t v=p->bar[k]; if (!v||v==0xFFFFFFFF) continue;
            if (v&1) klogf("[pci]        bar%d: io  0x%x\n",k,v&~3u);
            else { klogf("[pci]        bar%d: mem 0x%x%s\n",k,v&~0xFu,(v&0x8)?" (prefetch)":""); if (((v>>1)&3)==2) k++; } }
    }
    klogf("[pci] %d devices on %d bus(es)\n",pci_ndevs,nbus);
}
void pci_proc(char *o, int n){
    int p=0; for (int i=0;i<pci_ndevs && p<n-100;i++){ struct pcidev *d=&pci_devs[i];
        p+=ksnprintf(o+p,n-p,"%02x:%02x.%d %04x: %04x:%04x (rev %02x) irq %d\n",d->bus,d->dev,d->fn,d->cls>>16,d->vid,d->did,d->cls&0xFF,d->irq); }
}
uint32_t pci_find(uint8_t cls, uint8_t sub, uint32_t *bar0){
    for (int i=0;i<pci_ndevs;i++){
        struct pcidev *p=&pci_devs[i];
        if ((p->cls>>24)==cls && ((p->cls>>16)&0xFF)==sub){ if (bar0) *bar0=p->bar[0]; return 1; }
    }
    return 0;
}

/* ---------- framebuffer ---------- */
struct fbinfo fbi;
static uint32_t *fb;
static int pw;            /* pitch in pixels */
static int vgatext;       /* fallback: 80x25 VGA text mode at 0xB8000 */
static uint32_t *sh;      /* RAM shadow of the framebuffer text area: scrolling never READS video memory (reads over PCIe are ~100x slower than writes) */
static volatile uint16_t *const vga=(volatile uint16_t*)0xB8000;

/* Framebuffer source 1: linear framebuffer handed over by GRUB/multiboot (VESA/GOP) - works on real
   hardware and on any emulated GPU. Source 2: Bochs/QEMU VBE ports (fallback, always 1024x768x32). */
void fb_disable(void){ fb=NULL; fbi.width=fbi.height=0; }
int fb_init(uint32_t addr, uint32_t pitch, uint32_t w, uint32_t h, uint32_t bpp){
    if (addr && bpp==32 && w>=640 && h>=400 && pitch>=w*4){
        fbi.phys=addr; fbi.width=w; fbi.height=h; fbi.pitch=pitch; fbi.bpp=32;
        fb=(uint32_t*)ioremap(fbi.phys); pw=pitch/4; return 1;
    }
    uint32_t bar=0;
    if (!pci_find(3,0,&bar)) return -1;
    outw(0x1CE,0); uint16_t id=inw(0x1CF);
    if (id<0xB0C0 || id>0xB0CF) return -1;
    outw(0x1CE,4); outw(0x1CF,0);
    outw(0x1CE,1); outw(0x1CF,1024);
    outw(0x1CE,2); outw(0x1CF,768);
    outw(0x1CE,3); outw(0x1CF,32);
    outw(0x1CE,4); outw(0x1CF,0x41);
    fbi.phys=bar&~0xFu; fbi.width=1024; fbi.height=768; fbi.pitch=1024*4; fbi.bpp=32;
    fb=(uint32_t*)ioremap(fbi.phys); pw=1024;
    return 0;
}

/* ---------- text console on framebuffer: virtual terminals ---------- */
/* NVT virtual consoles, each with its own screen contents, cursor, colours, escape-sequence parser state and a scrollback ring.
   Only the active VT draws; the others just update their cell buffer. Fonts are scaled by an integer factor on big screens. */
#define COLS 256
#define ROWS 100
#define NVT 6
#define SB_LINES 500
struct con {
    uint16_t (*cells)[COLS];
    uint16_t (*sb)[COLS]; int sbhead, sbcount, view;                 /* scrollback ring (oldest line at sbhead) and how many lines we are scrolled back */
    int cx, cy, top, bot, scx, scy, curvis;
    uint8_t attr; int cfg, cbg, cbold, crev;
    int esc_state, esc_n, esc_priv, esc_p[8];
    int ready;
};
static uint16_t vt0_cells[ROWS][COLS];
static uint16_t vt0_sb[SB_LINES][COLS];                              /* static for VT1 so that the very first boot messages are kept too */
static struct con vts[NVT]={ [0]={ .cells=vt0_cells, .sb=vt0_sb, .curvis=1, .attr=0x07, .cfg=7, .ready=1 } };
static struct con *C=&vts[0];                                        /* the console currently being written */
static int active_vt;                                                /* the console shown on screen */
static int ncols=COLS, nrows=ROWS;                                   /* real size, depends on the video mode and the font scale */
static int gfx;
static int fsc=1, cwid=8, chgt=16;                                   /* font scale and cell size in pixels */
static int nl_mode=1;                                                /* 1: '\n' also does '\r' (kernel messages, ONLCR) */
static const uint32_t pal[16]={0x000000,0xAA0000,0x00AA00,0xAA5500,0x0000AA,0xAA00AA,0x00AAAA,0xAAAAAA,
                               0x555555,0xFF5555,0x55FF55,0xFFFF55,0x5555FF,0xFF55FF,0x55FFFF,0xFFFFFF};

static void con_init_state(struct con *c){
    c->top=0; c->bot=nrows-1; c->curvis=1; c->attr=0x07; c->cfg=7; c->cbg=0; c->cbold=c->crev=0;
    c->esc_state=0; c->cx=c->cy=0;
    for (int y=0;y<ROWS;y++) for (int x=0;x<COLS;x++) c->cells[y][x]=0x0720;
    c->ready=1;
}
static int con_ready(struct con *c){
    if (c->ready) return 1;
    if (!c->cells){ c->cells=kzalloc(sizeof(uint16_t)*ROWS*COLS); if (!c->cells) return 0; }
    if (!c->sb) c->sb=kzalloc(sizeof(uint16_t)*COLS*SB_LINES);        /* may stay NULL: then this VT has no scrollback */
    con_init_state(c); return 1;
}

static void con_reset_region(struct con *v){
    v->top=0; v->bot=nrows-1;
    if (v->cx>=ncols) v->cx=ncols-1;
    if (v->cy>=nrows) v->cy=nrows-1;
}

#define cells (C->cells)
#define cx (C->cx)
#define cy (C->cy)
#define top (C->top)
#define bot (C->bot)
#define scx (C->scx)
#define scy (C->scy)
#define curvis (C->curvis)
#define attr (C->attr)
#define cfg (C->cfg)
#define cbg (C->cbg)
#define cbold (C->cbold)
#define crev (C->crev)
#define esc_state (C->esc_state)
#define esc_n (C->esc_n)
#define esc_priv (C->esc_priv)
#define esc_p (C->esc_p)
#define LIVE() (C==&vts[active_vt] && !C->view)                      /* does the screen show this console's live contents? */

static void attr_update(void){
    int f=cfg|(cbold?8:0), b=cbg;
    if (crev) attr=(uint8_t)(((f&15)<<4)|(b&15));
    else attr=(uint8_t)(((b&15)<<4)|(f&15));
}
static void draw_cell_val(int x,int y,uint16_t c,int inv){
    if (vgatext){
        if (inv){ uint8_t a=c>>8; a=(uint8_t)((a<<4)|(a>>4)); c=(uint16_t)((c&0xFF)|(a<<8)); }
        vga[y*80+x]=c; return;
    }
    if (!fb || gfx) return;
    uint8_t a=c>>8, ch=c&0x7F;
    uint32_t fg=pal[a&15], bg=pal[a>>4];
    if (inv){ uint32_t t=fg; fg=bg; bg=t; }
    for (int r=0;r<16;r++){
        uint8_t bits=font8x16[ch][r];
        for (int sr=0;sr<fsc;sr++){
            int py=y*chgt+r*fsc+sr;
            uint32_t *p=fb+py*pw+x*cwid, *q=sh?sh+py*pw+x*cwid:NULL;
            for (int b=0;b<8;b++){ uint32_t v=(bits&(0x80>>b))?fg:bg; for (int k=0;k<fsc;k++){ p[b*fsc+k]=v; if (q) q[b*fsc+k]=v; } }
        }
    }
}
static void draw_cell(int x,int y,int inv){ if (!LIVE()) return; draw_cell_val(x,y,cells[y][x],inv); }
static void cursor_show(int on){ if(LIVE() && cx<ncols && cy<nrows && (curvis||!on)) draw_cell(cx,cy,on); }
/* row y of the screen while scrolled back: from the scrollback ring, then the live rows */
static const uint16_t *view_row(int y){
    int vl=C->sbcount-C->view+y;
    if (vl>=C->sbcount) return cells[vl-C->sbcount];
    return C->sb[(C->sbhead+vl)%SB_LINES];
}
static void view_redraw(void){
    if ((!fb && !vgatext) || C!=&vts[active_vt]) return;
    for (int y=0;y<nrows;y++){ const uint16_t *r=view_row(y); for (int x=0;x<ncols;x++) draw_cell_val(x,y,r[x],0); }
}
void console_redraw(void){
    if (!fb && !vgatext) return;
    struct con *sv=C; C=&vts[active_vt];
    if (C->view) view_redraw();
    else { for (int y=0;y<nrows;y++) for (int x=0;x<ncols;x++) draw_cell(x,y,0); cursor_show(1); }
    C=sv;
}
static void row_redraw(int y){ for (int x=0;x<ncols;x++) draw_cell(x,y,0); }
/* erase cells [x0,x1) of row y with the current background colour */
static void erase(int y,int x0,int x1){
    if (x0<0) x0=0; if (x1>ncols) x1=ncols; if (x0>=x1) return;
    uint8_t a=(uint8_t)((attr&0xF0)|0x07);
    for (int x=x0;x<x1;x++) cells[y][x]=(uint16_t)((a<<8)|' ');
    if (!LIVE()) return;
    if (fb && !gfx){
        uint32_t bg=pal[a>>4];
        for (int r=0;r<chgt;r++){ uint32_t *p=fb+(y*chgt+r)*pw+x0*cwid, *q=sh?sh+(y*chgt+r)*pw+x0*cwid:NULL; for (int i=0;i<(x1-x0)*cwid;i++){ p[i]=bg; if (q) q[i]=bg; } }
    } else if (vgatext) for (int x=x0;x<x1;x++) draw_cell(x,y,0);
}
static void sb_push(const uint16_t *row){
    if (!C->sb) return;
    int idx=(C->sbhead+C->sbcount)%SB_LINES;
    if (C->sbcount<SB_LINES) C->sbcount++; else C->sbhead=(C->sbhead+1)%SB_LINES;
    memcpy(C->sb[idx],row,sizeof(uint16_t)*COLS);
}
static void scroll_up(int n){
    int h=bot-top+1; if (n<1) return; if (n>h) n=h;
    if (top==0 && bot==nrows-1) for (int i=0;i<n;i++) sb_push(cells[i]);          /* lines leaving the screen go to the scrollback */
    memmove(&cells[top][0],&cells[top+n][0],sizeof(uint16_t)*COLS*(h-n));
    for (int y=bot-n+1;y<=bot;y++){
        uint8_t a=(uint8_t)((attr&0xF0)|0x07);
        for (int x=0;x<COLS;x++) cells[y][x]=(uint16_t)((a<<8)|' ');
    }
    if (!LIVE()) return;
    if (fb && !gfx){
        if (top==0 && bot==nrows-1){
            int lines=nrows*chgt;
            uint32_t bg=pal[((attr&0xF0)>>4)];
            if (sh){                                              /* scroll in RAM, then stream the result to video memory (write-only) */
                memmove(sh,sh+n*chgt*pw,(size_t)(lines-n*chgt)*pw*4);
                for (int y=lines-n*chgt;y<lines;y++) for (uint32_t x=0;x<fbi.width;x++) sh[y*pw+x]=bg;
                for (int y=0;y<lines;y++) memcpy(fb+y*pw,sh+y*pw,fbi.width*4);
            } else {
                memmove(fb,fb+n*chgt*pw,(size_t)(lines-n*chgt)*pw*4);
                for (int y=lines-n*chgt;y<lines;y++) for (uint32_t x=0;x<fbi.width;x++) fb[y*pw+x]=bg;
            }
        } else for (int y=top;y<=bot;y++) row_redraw(y);
    } else if (vgatext) for (int y=top;y<=bot;y++) row_redraw(y);
}
static void scroll_down(int n){
    int h=bot-top+1; if (n<1) return; if (n>h) n=h;
    memmove(&cells[top+n][0],&cells[top][0],sizeof(uint16_t)*COLS*(h-n));
    for (int y=top;y<top+n;y++){
        uint8_t a=(uint8_t)((attr&0xF0)|0x07);
        for (int x=0;x<COLS;x++) cells[y][x]=(uint16_t)((a<<8)|' ');
    }
    if (LIVE() && ((fb && !gfx) || vgatext)) for (int y=top;y<=bot;y++) row_redraw(y);
}
static void put_cell(char c){
    cells[cy][cx]=(uint16_t)(attr<<8)|(uint8_t)c; draw_cell(cx,cy,0);
}
static void linefeed(void){ if (cy==bot) scroll_up(1); else if (cy<nrows-1) cy++; }
static void newline(void){ cx=0; linefeed(); }
static void con_reset(void){
    cfg=7; cbg=0; cbold=crev=0; attr_update(); top=0; bot=nrows-1; curvis=1; esc_state=0; cx=cy=0;
    for (int y=0;y<nrows;y++) erase(y,0,ncols);
}
static void csi(char cmd){
    int a=esc_p[0], b=esc_p[1], n=a?a:1;
    if (esc_priv){
        if ((cmd=='h'||cmd=='l') && a==25) curvis=(cmd=='h');
        return;                         /* every other private mode (?1049, ?7, ?1000 ...) is ignored */
    }
    switch (cmd){
    case 'm':
        for (int i=0;i<=esc_n && i<8;i++){ int v=esc_p[i];
            if (v==0){ cfg=7; cbg=0; cbold=crev=0; }
            else if (v==1) cbold=1;
            else if (v==22) cbold=0;
            else if (v==7) crev=1;
            else if (v==27) crev=0;
            else if (v>=30&&v<=37) cfg=v-30;
            else if (v==39) cfg=7;
            else if (v>=40&&v<=47) cbg=v-40;
            else if (v==49) cbg=0;
            else if (v>=90&&v<=97){ cfg=v-90; cbold=1; }
            else if (v>=100&&v<=107) cbg=v-100;
            else if (v==38||v==48){ if (i+1<=esc_n && esc_p[i+1]==5) i+=2; else if (i+1<=esc_n && esc_p[i+1]==2) i+=4; }
        }
        attr_update(); break;
    case 'H': case 'f': cy=(a?a:1)-1; cx=(b?b:1)-1; if(cy>=nrows)cy=nrows-1; if(cx>=ncols)cx=ncols-1; break;
    case 'A': cy-=n; if(cy<top && cy+n>=top) cy=top; if(cy<0)cy=0; break;
    case 'B': cy+=n; if(cy>bot && cy-n<=bot) cy=bot; if(cy>=nrows)cy=nrows-1; break;
    case 'C': case 'a': cx+=n; if(cx>=ncols)cx=ncols-1; break;
    case 'D': cx-=n; if(cx<0)cx=0; break;
    case 'E': cy+=n; if(cy>=nrows)cy=nrows-1; cx=0; break;
    case 'F': cy-=n; if(cy<0)cy=0; cx=0; break;
    case 'G': case '`': cx=n-1; if(cx>=ncols)cx=ncols-1; break;
    case 'd': cy=n-1; if(cy>=nrows)cy=nrows-1; break;
    case 'J':
        if (a==0){ erase(cy,cx,ncols); for (int y=cy+1;y<nrows;y++) erase(y,0,ncols); }
        else if (a==1){ for (int y=0;y<cy;y++) erase(y,0,ncols); erase(cy,0,cx+1); }
        else if (a==2||a==3){ for (int y=0;y<nrows;y++) erase(y,0,ncols); }
        break;
    case 'K':
        if (a==0) erase(cy,cx,ncols); else if (a==1) erase(cy,0,cx+1); else if (a==2) erase(cy,0,ncols);
        break;
    case 'L': if (cy>=top && cy<=bot){ int st=top; top=cy; scroll_down(n); top=st; } break;
    case 'M': if (cy>=top && cy<=bot){ int st=top; top=cy; scroll_up(n); top=st; } break;
    case 'S': scroll_up(n); break;
    case 'T': scroll_down(n); break;
    case '@': { int m=ncols-cx; if (n>m) n=m;
        memmove(&cells[cy][cx+n],&cells[cy][cx],sizeof(uint16_t)*(ncols-cx-n));
        for (int x=cx;x<cx+n;x++) cells[cy][x]=(uint16_t)(((attr&0xF0)|7)<<8|' ');
        row_redraw(cy); break; }
    case 'P': { int m=ncols-cx; if (n>m) n=m;
        memmove(&cells[cy][cx],&cells[cy][cx+n],sizeof(uint16_t)*(ncols-cx-n));
        for (int x=ncols-n;x<ncols;x++) cells[cy][x]=(uint16_t)(((attr&0xF0)|7)<<8|' ');
        row_redraw(cy); break; }
    case 'X': erase(cy,cx,cx+n); break;
    case 'r': { int t=(a?a:1)-1, bt=(b?b:nrows)-1; if (bt>=nrows) bt=nrows-1;
        if (t<bt){ top=t; bot=bt; } cx=0; cy=0; break; }
    case 's': scx=cx; scy=cy; break;
    case 'u': cx=scx; cy=scy; break;
    }
}
static void con_putc(char c){
    if (C->view){ C->view=0; if (C==&vts[active_vt]) console_redraw(); }          /* new output returns to the live screen */
    cursor_show(0);
    if (esc_state==1){
        esc_state=0;
        switch (c){
        case '[': esc_state=2; esc_n=0; esc_priv=0; for(int i=0;i<8;i++) esc_p[i]=0; break;
        case ']': esc_state=4; break;                                            /* OSC (hyperlinks, titles): swallowed */
        case '(': case ')': case '*': case '+': case '#': esc_state=3; break;   /* charset: swallow the next byte */
        case '7': scx=cx; scy=cy; break;
        case '8': cx=scx; cy=scy; break;
        case 'M': if (cy==top) scroll_down(1); else if (cy>0) cy--; break;
        case 'D': linefeed(); break;
        case 'E': newline(); break;
        case 'c': con_reset(); break;
        default: break;
        }
    }
    else if (esc_state==3) esc_state=0;
    else if (esc_state==4){ if (c==7) esc_state=0; else if (c==27) esc_state=5; }
    else if (esc_state==5) esc_state=0;                                             /* ESC \ terminates the OSC string */
    else if (esc_state==2){
        if (c>='0'&&c<='9') esc_p[esc_n]=esc_p[esc_n]*10+(c-'0');
        else if (c==';'){ if(esc_n<7) esc_n++; }
        else if (c=='?'||c=='>'||c=='='||c=='<') esc_priv=1;
        else if (c>=0x20 && c<=0x2F) { }
        else if (c>=0x40 && c<=0x7E){ csi(c); esc_state=0; }
        else if (c==27) esc_state=1;
        else if (c=='\n'||c=='\r'||c=='\b') { esc_state=0; }
    }
    else switch (c){
    case 27: esc_state=1; break;
    case '\n': case 11: case 12: if (nl_mode) cx=0; linefeed(); break;
    case '\r': cx=0; break;
    case '\b': if(cx>0) cx--; break;
    case '\t': cx=(cx+8)&~7; if(cx>=ncols) cx=ncols-1; break;
    case 7: break;
    default:
        if ((uint8_t)c<32) break;
        if (cx>=ncols){ cx=0; linefeed(); }
        put_cell(c); cx++; break;
    }
    cursor_show(1);
}
void console_nl(int crlf){ nl_mode=crlf; }
/* One character into console idx (interrupt-safe: the keyboard IRQ echoes into consoles too). Only VT1 is mirrored to the serial port. */
static void vt_putc_raw(int idx, char c){
    uint32_t fl=irq_save(); struct con *sv=C; C=&vts[idx];
    if (con_ready(C)) con_putc(c);
    C=sv; irq_restore(fl);
}
void vt_putc(int idx, char c){ if (idx==0) serial_putc(c); vt_putc_raw(idx,c); }
void vt_write(int idx, const char *s, size_t n){ for (size_t i=0;i<n;i++) vt_putc(idx,s[i]); }
void console_putc(char c){ serial_putc(c); vt_putc_raw(active_vt,c); }                    /* kernel messages: the VT on screen, and the serial port */
void console_write(const char *s, size_t n){ for (size_t i=0;i<n;i++) console_putc(s[i]); }
void console_size(int *r,int *c,int *w,int *h){
    *r=nrows; *c=ncols; *w=vgatext?640:(fbi.width?(int)fbi.width:1024); *h=vgatext?400:(fbi.height?(int)fbi.height:768);
}
/* cell grid from the framebuffer size: the 8x16 font is scaled by an integer factor on big screens (fontscale=N on the command line overrides) */
static void con_geometry(void){
    uint32_t w=fbi.width; fsc=1;
    if (w>=3200) fsc=3; else if (w>=1600) fsc=2;
    char v[8]; if (cmdline_get("fontscale",v,sizeof v) && v[0]>='1' && v[0]<='4') fsc=v[0]-'0';
    while (fsc>1 && (int)(w/(8*fsc))<80) fsc--;
    cwid=8*fsc; chgt=16*fsc;
    ncols=fbi.width/cwid; if (ncols>COLS) ncols=COLS;
    nrows=fbi.height/chgt; if (nrows>ROWS) nrows=ROWS;
}
static void shadow_alloc(void){
#if CONFIG_CONSOLE_SHADOW
    if (sh){ kfree(sh); sh=NULL; }
    sh=kmalloc((size_t)pw*nrows*chgt*4+64);                 /* may be NULL: then we fall back to direct (slow) scrolling */
    if (sh) memset(sh,0,(size_t)pw*nrows*chgt*4);
#endif
}
void console_init(void){
    if (fb){
        con_geometry(); shadow_alloc();
        for (uint32_t y=0;y<fbi.height;y++) for (uint32_t x=0;x<fbi.width;x++) fb[y*pw+x]=0;
    }
#if CONFIG_VGA_TEXT_FALLBACK
    if (!fb){ vgatext=1; ncols=80; nrows=25; outb(0x3D4,0x0A); outb(0x3D5,0x20); }   /* no linear fb: VGA text mode, hide HW cursor */
#endif
    C=&vts[0]; active_vt=0; con_init_state(&vts[0]);
    if (vgatext) for (int i=0;i<80*25;i++) vga[i]=0x0720;
    attr_update(); cursor_show(1);
}
/* video mode changed at run time (gpu.c): recompute the text geometry, rebuild the shadow copy and redraw */
void console_mode_changed(void){
    if (!fb) return;
    pw=fbi.pitch/4;
    con_geometry(); shadow_alloc();
    for (int i=0;i<NVT;i++) if (vts[i].ready){
        struct con *v=&vts[i]; v->view=0; con_reset_region(v);
    }
    for (uint32_t y=0;y<fbi.height;y++) for (uint32_t x=0;x<fbi.width;x++) fb[y*pw+x]=0;
    if (!gfx) console_redraw();
}
/* ---- virtual terminals ---- */
int console_active_vt(void){ return active_vt; }
void console_vt_switch(int n){
    if (n<0 || n>=NVT || gfx || n==active_vt || !vts[n].ready) return;       /* a VT exists once something has written to it (getty opens it at boot) */
    uint32_t fl=irq_save(); struct con *sv=C;
    vts[active_vt].view=0; active_vt=n; vts[n].view=0;
    for (uint32_t y=0;y<(uint32_t)nrows*chgt && fb;y++) memset(fb+y*pw,0,fbi.width*4);
    if (sh) for (int y=0;y<nrows*chgt;y++) memset(sh+y*pw,0,fbi.width*4);
    console_redraw();
    C=sv; irq_restore(fl);
}
/* Shift+PgUp/PgDn: look at the scrollback of the visible console (delta > 0 goes back in time) */
void console_scroll_view(int delta){
    uint32_t fl=irq_save(); struct con *sv=C; C=&vts[active_vt];
    int v=C->view+delta; if (v<0) v=0; if (v>C->sbcount) v=C->sbcount;
    if (v!=C->view){ int was=C->view; C->view=v; if (v==0) console_redraw(); else { if (!was) cursor_show(0); view_redraw(); } }
    C=sv; irq_restore(fl);
}
int console_view_page(void){ return nrows>2?nrows/2:1; }
static int gfx_owner;
/* if the process that switched the console to graphics mode (X server) dies, give the text console back - otherwise the screen stays frozen */
void console_owner_exit(int pid){ if (gfx_owner && pid==gfx_owner){ gfx_owner=0; console_set_graphics(0); kbd_set_gfx(0); } }
void console_set_graphics(int on){ gfx=on; if(!on){ if (sh) for (int y=0;y<nrows*chgt;y++) memset(sh+y*pw,0,fbi.width*4); console_redraw(); } }
int console_graphics(void){ return gfx; }
#undef cells
#undef cx
#undef cy
#undef top
#undef bot
#undef scx
#undef scy
#undef curvis
#undef attr
#undef cfg
#undef cbg
#undef cbold
#undef crev
#undef esc_state
#undef esc_n
#undef esc_priv
#undef esc_p

/* ---------- input event queue ---------- */
#define EVQ 512
static struct input_event evq[EVQ]; static volatile uint32_t evh, evt;
int evq_open_count;
void evq_push(uint32_t type, uint32_t code, int32_t value){
    uint32_t n=(evt+1)%EVQ; if (n==evh) evh=(evh+1)%EVQ;
    evq[evt].type=type; evq[evt].code=code; evq[evt].value=value; evt=n;
    wakeup(&evq);
}
static int ev_read(struct file *f, void *b, size_t n){
    (void)f; size_t cnt=n/sizeof(struct input_event); if(!cnt) return -EINVAL;
    uint32_t fl=irq_save();
    while (evh==evt){
        if (current->killed){ irq_restore(fl); return -EINTR; }
        sleep_on(&evq);
    }
    size_t k=0; struct input_event *o=b;
    while (k<cnt && evh!=evt){ o[k++]=evq[evh]; evh=(evh+1)%EVQ; }
    irq_restore(fl); return (int)(k*sizeof(struct input_event));
}
static int ev_poll(struct file *f){ (void)f; return evh!=evt ? POLLIN : 0; }
static int ev_ioctl(struct file *f, uint32_t c, uint32_t a){ (void)f;(void)a; if(c==0x4501){ evh=evt; return 0; } return -ENOTTY; }
static const struct fops ev_ops={ev_read,NULL,ev_ioctl,ev_poll,NULL};

/* ---------- keyboard ---------- */
static const char km[]="\0\0331234567890-=\b\tqwertyuiop[]\r\0asdfghjkl;'`\0\\zxcvbnm,./\0*\0 ";
static const char kms[]="\0\033!@#$%^&*()_+\b\tQWERTYUIOP{}\r\0ASDFGHJKL:\"~\0|ZXCVBNM<>?\0*\0 ";
static int shift, ctrl, alt, caps, kgfx, ext;
void kbd_set_gfx(int on){ kgfx=on; }
/* Common key path (PS/2 set-1 scancodes; USB HID keys are translated to the same codes): code = scancode without 0x80, e = 0xE0-extended, press = 1/0 */
void kbd_event(uint8_t code, int e, int press){
    uint32_t lk=code;
    if (e){
        switch(code){ case 0x48:lk=103;break; case 0x50:lk=108;break; case 0x4B:lk=105;break; case 0x4D:lk=106;break;
          case 0x47:lk=102;break; case 0x4F:lk=107;break; case 0x53:lk=111;break; case 0x49:lk=104;break; case 0x51:lk=109;break;
          case 0x52:lk=110;break; case 0x1C:lk=96;break; case 0x1D:lk=97;break; case 0x38:lk=100;break; case 0x35:lk=98;break; default: lk=0; }
    }
    if (lk) evq_push(1,lk,press);
    if (!e && (code==0x2A||code==0x36)){ shift=press; return; }
    if (code==0x1D){ ctrl=press; return; }
    if (code==0x38){ alt=press; return; }                                   /* left and right (E0 38) Alt */
    if (!press) return;
    if (!e && code==0x3A){ caps=!caps; return; }
    if (kgfx) return;
    /* console control keys: Alt+F1..F6 / Alt+Left/Right switch virtual terminals, Shift+PgUp/PgDn/Home/End scroll back */
    if (alt && !e && code>=0x3B && code<=0x40){ console_vt_switch(code-0x3B); return; }
    if (alt && e && code==0x4B){ int n=console_active_vt()-1; if (n>=0) console_vt_switch(n); return; }
    if (alt && e && code==0x4D){ console_vt_switch(console_active_vt()+1); return; }
    if (shift && e && code==0x49){ console_scroll_view(console_view_page()); return; }
    if (shift && e && code==0x51){ console_scroll_view(-console_view_page()); return; }
    if (shift && e && code==0x47){ console_scroll_view(1<<20); return; }
    if (shift && e && code==0x4F){ console_scroll_view(-(1<<20)); return; }
    char c=0;
    if (e){
        const char *s=0;
        switch(code){ case 0x48:s="\033[A";break; case 0x50:s="\033[B";break; case 0x4D:s="\033[C";break; case 0x4B:s="\033[D";break;
          case 0x47:s="\033[H";break; case 0x4F:s="\033[F";break; case 0x53:s="\033[3~";break; case 0x1C:c='\r';break; }
        if (s) while(*s) tty_input(*s++);
        else if (c) tty_input(c);
        return;
    }
    if (code<sizeof km-1){
        c=shift?kms[code]:km[code];
        if (caps && c>='a'&&c<='z') c-=32; else if (caps && c>='A'&&c<='Z' && !shift) c+=0;
        if (caps && shift && c>='A'&&c<='Z') c+=32;
    }
    if (c){ if (ctrl && c>='a'&&c<='z') c-=96; else if (ctrl && c>='A'&&c<='Z') c-=64; tty_input(c); }
}
static void kbd_irq(struct regs *r){
    (void)r;
    uint8_t st=inb(0x64); if (!(st&1) || (st&0x20)) return;
    uint8_t sc=inb(0x60);
    if (sc==0xE0){ ext=1; return; }
    int press=!(sc&0x80); uint8_t code=sc&0x7F;
    int e=ext; ext=0;
    kbd_event(code,e,press);
}
void keyboard_init(void){ irq_install(1,kbd_irq); }

/* ---------- PS/2 mouse ---------- */
static uint8_t mpk[3]; static int mi, mbtn;
static void kwait_w(void){ for(int i=0;i<100000 && (inb(0x64)&2);i++); }
static void kwait_r(void){ for(int i=0;i<100000 && !(inb(0x64)&1);i++); }
static void mwrite(uint8_t v){ kwait_w(); outb(0x64,0xD4); kwait_w(); outb(0x60,v); kwait_r(); inb(0x60); }
static void mouse_irq(struct regs *r){
    (void)r;
    uint8_t st=inb(0x64); if (!(st&1) || !(st&0x20)) return;
    uint8_t b=inb(0x60);
    if (mi==0 && !(b&8)) return;
    mpk[mi++]=b;
    if (mi<3) return;
    mi=0;
    int dx=mpk[1]-((mpk[0]<<4)&0x100), dy=mpk[2]-((mpk[0]<<3)&0x100);
    if (dx) evq_push(2,0,dx);
    if (dy) evq_push(2,1,-dy);
    int nb=mpk[0]&7;
    for (int i=0;i<3;i++) if ((nb^mbtn)&(1<<i)) evq_push(1,0x110+i,(nb>>i)&1);
    mbtn=nb;
}
void mouse_init(void){
    kwait_w(); outb(0x64,0xA8);
    kwait_w(); outb(0x64,0x20); kwait_r(); uint8_t cfg=inb(0x60);
    cfg|=2; cfg&=~0x20;
    kwait_w(); outb(0x64,0x60); kwait_w(); outb(0x60,cfg);
    mwrite(0xF6); mwrite(0xF4);
    irq_install(12,mouse_irq);
}

/* ---------- TTY line discipline (Linux termios compatible) ---------- */
#define L_ISIG 1
#define L_ICANON 2
#define L_ECHO 8
#define I_ICRNL 0x100
struct ktermios { uint32_t iflag, oflag, cflag, lflag; uint8_t line; uint8_t cc[19]; };
struct ttyst {
    char line[256]; int llen;
    char rbuf[2048]; volatile uint32_t rh, rt;
    struct ktermios t; int eof, fg, ready;
    /* pseudo-terminal state (is_pty): the slave side is this tty, the master reads obuf and writes into tty_input_st() */
    int is_pty, used, idx, hup;
    char obuf[4096]; volatile uint32_t oh, ot;
    uint16_t rows, cols;
};
static struct ttyst vtty[NVT];                   /* one tty per virtual console; vtty[0] is "the console" */
#define NPTY 8
static struct ttyst ptys[NPTY];
static void tty_setup(struct ttyst *T){
    if (T->ready) return; T->ready=1;
    T->t.iflag=I_ICRNL|0x400|0x4; T->t.oflag=5; T->t.cflag=0xBF|0x30; T->t.lflag=L_ISIG|L_ICANON|L_ECHO|0x10|0x20|0x8000|0x200|0x800;
    T->t.cc[0]=3; T->t.cc[1]=28; T->t.cc[2]=127; T->t.cc[3]=21; T->t.cc[4]=4; T->t.cc[5]=0; T->t.cc[6]=1; T->t.cc[8]=17; T->t.cc[9]=19; T->t.cc[10]=26;
}
int tty_get_fg(void){ return vtty[0].fg; }
void tty_set_fg(int pg){ vtty[0].fg=pg; }

static void rpush(struct ttyst *T, char c){ uint32_t n=(T->rt+1)%sizeof T->rbuf; if(n!=T->rh){ T->rbuf[T->rt]=c; T->rt=n; } }
static void opush(struct ttyst *T, char c){ uint32_t n=(T->ot+1)%sizeof T->obuf; if(n!=T->oh){ T->obuf[T->ot]=c; T->ot=n; } }
/* echo / slave output: the console, or the master's read buffer for a pty (with ONLCR when enabled) */
static void techo(struct ttyst *T, char c){
    if (!T->is_pty){ vt_putc((int)(T-vtty),c); return; }
    if (c=='\n' && (T->t.oflag&1) && (T->t.oflag&4)) opush(T,'\r');
    opush(T,c); wakeup(&T->obuf);
}
#define T_ECHO() (T->t.lflag&L_ECHO)
static void tty_input_st(struct ttyst *T, char c){
    tty_setup(T);
    if (c=='\r' && (T->t.iflag&I_ICRNL)) c='\n';
    else if (c=='\n' && (T->t.iflag&0x40)) c='\r';
    if ((T->t.lflag&L_ISIG) && c==(char)T->t.cc[0]){
        if (T_ECHO()){ techo(T,'^'); techo(T,'C'); techo(T,'\n'); }
        T->llen=0; T->rh=T->rt;
        if (T->fg>0) kill_pgrp(T->fg,2);
        wakeup(T);
        return;
    }
    if (T->t.lflag&L_ICANON){
        if (c==127||c=='\b'){ if(T->llen>0){ T->llen--; if(T_ECHO()){ techo(T,'\b'); techo(T,' '); techo(T,'\b'); } } return; }
        if (c==21){ while(T->llen>0){ T->llen--; if(T_ECHO()){ techo(T,'\b'); techo(T,' '); techo(T,'\b'); } } return; }
        if (c==4){
            if (T->llen==0) T->eof=1;
            else { for(int i=0;i<T->llen;i++) rpush(T,T->line[i]); T->llen=0; }
            wakeup(T); return;
        }
        if (c=='\n'){
            if (T_ECHO()) techo(T,'\n');
            for (int i=0;i<T->llen;i++) rpush(T,T->line[i]);
            rpush(T,'\n'); T->llen=0; wakeup(T); return;
        }
        if (c==27) return;
        if (T->llen<255){ T->line[T->llen++]=c; if(T_ECHO()) techo(T,c); }
    } else {
        if (T_ECHO()) techo(T,c);
        rpush(T,c); wakeup(T);
    }
}
void tty_input(char c){ tty_input_st(&vtty[console_active_vt()],c); }     /* keyboard: the visible VT */
void tty_input_serial(char c){ tty_input_st(&vtty[0],c); }                 /* serial console: VT1 */

/* which tty does this open file refer to? console / pty slave (/dev/pts/N) / controlling tty (/dev/tty) */
static struct ttyst *TT(struct file *f){
    long p=(f&&f->ino)?(long)f->ino->priv:0;
    if (p==-1){                                             /* /dev/tty: the controlling terminal of the caller */
        if (current && current->ctty>=101 && current->ctty<101+NVT) return &vtty[current->ctty-101];
        return current&&current->ctty>0&&current->ctty<=NPTY?&ptys[current->ctty-1]:&vtty[0];
    }
    if (p==99) return &vtty[console_active_vt()];           /* /dev/tty0: whatever is on screen */
    if (p>=101 && p<101+NVT) return &vtty[p-101];           /* /dev/tty1../dev/tty6 */
    if (p>0 && p<=NPTY) return &ptys[p-1];
    return &vtty[0];
}
static int tty_read(struct file *f, void *b, size_t n){
    struct ttyst *T=TT(f);
    tty_setup(T);
    char *o=b; size_t k=0;
    uint32_t fl=irq_save();
    int vmin=(T->t.lflag&L_ICANON)?1:T->t.cc[6], vtime=T->t.cc[5];
    uint32_t deadline=0;
    while (T->rh==T->rt && !T->eof){
        if (T->is_pty && T->hup){ irq_restore(fl); return 0; }
        if (sig_pending(current)){ irq_restore(fl); return -EINTR; }
        if (f->flags&O_NONBLOCK){ irq_restore(fl); return -EAGAIN; }
        if (vmin==0){
            if (!vtime){ irq_restore(fl); return 0; }
            if (!deadline) deadline=ticks+vtime*10;
            if ((int32_t)(ticks-deadline)>=0){ irq_restore(fl); return 0; }
            current->wake_tick=deadline; sleep_on(T); current->wake_tick=0; continue;
        }
        sleep_on(T);
    }
    if (T->rh==T->rt && T->eof){ T->eof=0; irq_restore(fl); return 0; }
    while (k<n && T->rh!=T->rt){
        char c=T->rbuf[T->rh]; T->rh=(T->rh+1)%sizeof T->rbuf; o[k++]=c;
        if ((T->t.lflag&L_ICANON) && c=='\n') break;
    }
    irq_restore(fl); return (int)k;
}
static int tty_write(struct file *f, const void *b, size_t n){
    struct ttyst *T=TT(f); tty_setup(T);
    if (T->is_pty){ const char *s=b; for (size_t i=0;i<n;i++) techo(T,s[i]); return (int)n; }
    console_nl(!((T->t.oflag&1) && !(T->t.oflag&4)));   /* LF-only only when OPOST is on and ONLCR was explicitly cleared (ncurses nonl) */
    vt_write((int)(T-vtty),b,n); console_nl(1); return (int)n;
}
static int tty_poll(struct file *f){ struct ttyst *T=TT(f); return (T->rh!=T->rt || T->eof || (T->is_pty&&T->hup)) ? POLLIN|POLLOUT : POLLOUT; }
static int tty_ioctl(struct file *f, uint32_t c, uint32_t a){
    struct ttyst *T=TT(f); tty_setup(T);
    switch (c){
    case 0x5401: if(!uptr_ok((void*)a,36)) return -EFAULT; memcpy((void*)a,&T->t,36); return 0;
    case 0x5402: case 0x5403: case 0x5404:
        if(!uptr_ok((void*)a,36)) return -EFAULT; memcpy(&T->t,(void*)a,36);
        if (c==0x5404) T->rh=T->rt;
        T->llen=0; return 0;
    case 0x5413: if(!uptr_ok((void*)a,8)) return -EFAULT; if (T->is_pty){ ((uint16_t*)a)[0]=T->rows; ((uint16_t*)a)[1]=T->cols; ((uint16_t*)a)[2]=0; ((uint16_t*)a)[3]=0; return 0; } { int r,c,w,h; console_size(&r,&c,&w,&h); ((uint16_t*)a)[0]=r; ((uint16_t*)a)[1]=c; ((uint16_t*)a)[2]=w; ((uint16_t*)a)[3]=h; } return 0;
    case 0x5414: if (T->is_pty && uptr_ok((void*)a,8)){ T->rows=((uint16_t*)a)[0]; T->cols=((uint16_t*)a)[1]; if (T->fg>0) kill_pgrp(T->fg,28); } return 0;   /* TIOCSWINSZ -> SIGWINCH */
    case 0x540E: if (current){ if (T->is_pty) current->ctty=T->idx+1; else current->ctty=101+(int)(T-vtty); } return 0;                                  /* TIOCSCTTY */
    case 0x540F: if(!uptr_ok((void*)a,4)) return -EFAULT; *(int*)a=T->fg?T->fg:current->pgid; return 0;
    case 0x5410: if(!uptr_ok((void*)a,4)) return -EFAULT; T->fg=*(int*)a; return 0;
    case 0x5422: return 0;
    case 0x5429: if(!uptr_ok((void*)a,4)) return -EFAULT; *(int*)a=current->sid; return 0;
    case 0x541B: if(!uptr_ok((void*)a,4)) return -EFAULT; *(int*)a=(int)((T->rt+sizeof T->rbuf-T->rh)%sizeof T->rbuf); return 0;
    case 0x540B: T->rh=T->rt; T->llen=0; return 0;
    case 0x5421: return 0;
    case 0x4B3A: if (T->is_pty) return -ENOTTY; gfx_owner=(a==1)?current->pid:0; console_set_graphics(a==1); kbd_set_gfx(a==1); T->rh=T->rt; T->llen=0; return 0;
    case 0x4B3B: if(!uptr_ok((void*)a,4)) return -EFAULT; *(int*)a=console_graphics(); return 0;
    /* Linux VT / KD ioctls used by X servers (kdrive/Xorg): single fake VT 1, always active */
    case 0x5600: if (T->is_pty) return -ENOTTY; if(!uptr_ok((void*)a,4)) return -EFAULT; *(int*)a=console_active_vt()+1; return 0;                       /* VT_OPENQRY */
    case 0x5601: if(!uptr_ok((void*)a,8)) return -EFAULT; memset((void*)a,0,8); return 0;             /* VT_GETMODE: VT_AUTO */
    case 0x5606: console_vt_switch((int)a-1); return 0;                                                  /* VT_ACTIVATE */
    case 0x5602: case 0x5605: case 0x5607: case 0x5608: return 0;                        /* VT_SETMODE/RELDISP/ACTIVATE/WAITACTIVE/DISALLOCATE */
    case 0x5603: if(!uptr_ok((void*)a,6)) return -EFAULT; { uint16_t *v=(uint16_t*)a; v[0]=(uint16_t)(console_active_vt()+1); v[1]=0; v[2]=(uint16_t)((1<<(console_active_vt()+1))|1); } return 0;   /* VT_GETSTATE */
    case 0x4B30: case 0x4B45: case 0x4B32: return 0;                                                  /* KDMKTONE / KDSKBMODE / KDSETLED */
    case 0x4B44: if(!uptr_ok((void*)a,4)) return -EFAULT; *(int*)a=3; return 0;                       /* KDGKBMODE */
    case 0x4B33: if(!uptr_ok((void*)a,1)) return -EFAULT; *(char*)a=2; return 0;                      /* KDGKBTYPE */
    /* nex-private */
    case 0x7001: { int fl=0; if(T->t.lflag&L_ECHO) fl|=1; if(T->t.lflag&L_ICANON) fl|=2; if(T->t.lflag&L_ISIG) fl|=4;
        if(!uptr_ok((void*)a,4)) return -EFAULT; *(int*)a=fl; return 0; }
    case 0x7002: T->t.lflag&=~(L_ECHO|L_ICANON|L_ISIG); if(a&1) T->t.lflag|=L_ECHO; if(a&2) T->t.lflag|=L_ICANON; if(a&4) T->t.lflag|=L_ISIG; T->llen=0; return 0;
    case 0x7003: T->fg=(int)a; return 0;
    case 0x7010: console_set_graphics((int)a); kbd_set_gfx((int)a); T->rh=T->rt; T->llen=0; return 0;
    }
    return -ENOTTY;
}
static const struct fops tty_ops={tty_read,tty_write,tty_ioctl,tty_poll,NULL};

/* ---- pseudo terminals: /dev/ptmx (master, allocates a pty on first use) and /dev/pts/N (slave, same ops as the console tty) ---- */
static struct ttyst *pty_of_master(struct file *f){
    if (!f->priv){
        for (int i=0;i<NPTY;i++) if (!ptys[i].used){
            struct ttyst *P=&ptys[i]; memset(P,0,sizeof *P); P->used=1; P->idx=i; P->is_pty=1; P->rows=24; P->cols=80; tty_setup(P);
            f->priv=P; break;
        }
    }
    return f->priv;
}
static int ptm_read(struct file *f, void *b, size_t n){
    struct ttyst *P=pty_of_master(f); if (!P) return -EIO;
    char *o=b; size_t k=0; uint32_t fl=irq_save();
    while (P->oh==P->ot){
        if (P->hup){ irq_restore(fl); return 0; }
        if (sig_pending(current)){ irq_restore(fl); return -EINTR; }
        if (f->flags&O_NONBLOCK){ irq_restore(fl); return -EAGAIN; }
        sleep_on(&P->obuf);
    }
    while (k<n && P->oh!=P->ot){ o[k++]=P->obuf[P->oh]; P->oh=(P->oh+1)%sizeof P->obuf; }
    irq_restore(fl); return (int)k;
}
static int ptm_write(struct file *f, const void *b, size_t n){
    struct ttyst *P=pty_of_master(f); if (!P) return -EIO;
    const char *s=b; for (size_t i=0;i<n;i++) tty_input_st(P,s[i]);
    return (int)n;
}
static int ptm_poll(struct file *f){ struct ttyst *P=f->priv; if (!P) return POLLOUT; return (P->oh!=P->ot||P->hup)?POLLIN|POLLOUT:POLLOUT; }
static int ptm_ioctl(struct file *f, uint32_t c, uint32_t a){
    struct ttyst *P=pty_of_master(f); if (!P) return -EIO;
    if (c==0x80045430){ if(!uptr_ok((void*)a,4)) return -EFAULT; *(int*)a=P->idx; return 0; }   /* TIOCGPTN */
    if (c==0x40045431 || c==0x40045432) return 0;                                              /* TIOCSPTLCK / TIOCSIG-ish: accept */
    if (c==0x5413){ if(!uptr_ok((void*)a,8)) return -EFAULT; ((uint16_t*)a)[0]=P->rows; ((uint16_t*)a)[1]=P->cols; ((uint16_t*)a)[2]=0; ((uint16_t*)a)[3]=0; return 0; }
    if (c==0x5414){ if(!uptr_ok((void*)a,8)) return -EFAULT; P->rows=((uint16_t*)a)[0]; P->cols=((uint16_t*)a)[1]; if (P->fg>0) kill_pgrp(P->fg,28); return 0; }
    if (c==0x5401){ if(!uptr_ok((void*)a,36)) return -EFAULT; memcpy((void*)a,&P->t,36); return 0; }
    if (c==0x5402||c==0x5403||c==0x5404){ if(!uptr_ok((void*)a,36)) return -EFAULT; memcpy(&P->t,(void*)a,36); return 0; }
    return -ENOTTY;
}
static void ptm_close(struct file *f){
    struct ttyst *P=f->priv; if (!P) return;
    P->hup=1; if (P->fg>0) kill_pgrp(P->fg,1);                      /* SIGHUP to the foreground group */
    wakeup(P); wakeup(&P->obuf); P->used=0; f->priv=NULL;
}
static const struct fops ptm_ops={ptm_read,ptm_write,ptm_ioctl,ptm_poll,ptm_close};

/* ---------- misc devices ---------- */
static int null_read(struct file *f, void *b, size_t n){ (void)f;(void)b;(void)n; return 0; }
static int null_write(struct file *f, const void *b, size_t n){ (void)f;(void)b; return (int)n; }
static int zero_read(struct file *f, void *b, size_t n){ (void)f; memset(b,0,n); return (int)n; }
static int rnd_read(struct file *f, void *b, size_t n){
    (void)f; static uint32_t s=2463534242u; uint8_t *o=b;
    for (size_t i=0;i<n;i++){ s^=s<<13; s^=s>>17; s^=s<<5; o[i]=(uint8_t)(s^ticks); } return (int)n;
}
static int fb_ioctl(struct file *f, uint32_t c, uint32_t a){
    (void)f;
    if (c==0x7100 && uptr_ok((void*)a,sizeof fbi)){ memcpy((void*)a,&fbi,sizeof fbi); return 0; }
    if (c==0x4600 && uptr_ok((void*)a,160)){ uint32_t *v=(uint32_t*)a; memset(v,0,160);   /* FBIOGET_VSCREENINFO */
        v[0]=fbi.width; v[1]=fbi.height; v[2]=fbi.width; v[3]=gpu_virtual_height(); v[5]=gpu_yoffset(); v[6]=32;
        v[8]=16; v[9]=8; v[11]=8; v[12]=8; v[14]=0; v[15]=8; return 0; }       /* red@16 green@8 blue@0 */
    if (c==0x4602 && uptr_ok((void*)a,68)){ uint32_t *v=(uint32_t*)a; memset(v,0,68);     /* FBIOGET_FSCREENINFO */
        memcpy((void*)a,"nexfb",6); v[4]=fbi.phys; v[5]=gpu_present()?gpu_vram():fbi.pitch*fbi.height; v[7]=0; v[8]=2; v[11]=fbi.pitch; return 0; }
    if (c==0x4601 && uptr_ok((void*)a,160)){                                              /* FBIOPUT_VSCREENINFO */
        uint32_t *v=(uint32_t*)a;
        if (v[6] && v[6]!=32) return -EINVAL;
        if (v[0]!=fbi.width || v[1]!=fbi.height || (v[3] && v[3]!=gpu_virtual_height())){
            if (!gpu_present()) return (v[0]==fbi.width && v[1]==fbi.height)?0:-EINVAL;
            int r=gpu_set_mode(v[0],v[1],v[3]); if (r) return r;
        }
        return 0; }
    if (c==0x4606){                                                                       /* FBIOPAN_DISPLAY: var.yoffset */
        if (!uptr_ok((void*)a,160)) return -EFAULT;
        if (!gpu_present()) return 0;
        return gpu_pan(((uint32_t*)a)[5]); }
    if (c==0x4611) return 0;                                                              /* FBIOBLANK */
    return -ENOTTY;
}
static const struct fops null_ops={null_read,null_write,NULL,NULL,NULL};
static const struct fops zero_ops={zero_read,null_write,NULL,NULL,NULL};
static const struct fops rnd_ops={rnd_read,null_write,NULL,NULL,NULL};
static const struct fops fb_ops={null_read,null_write,fb_ioctl,NULL,NULL};

void devices_register(void){
    vfs_mkdev("/dev/console",&tty_ops,NULL);
    vfs_mkdev("/dev/tty",&tty_ops,(void*)-1);            /* controlling terminal of the calling process */
    vfs_mkdev("/dev/ptmx",&ptm_ops,NULL);
    vfs_create("/dev/pts",NULL,T_DIR,0755);
    for (int i=0;i<NPTY;i++){ char p[16]; ksnprintf(p,sizeof p,"/dev/pts/%d",i); vfs_mkdev(p,&tty_ops,(void*)(long)(i+1)); }
    vfs_mkdev("/dev/tty0",&tty_ops,(void*)99);                       /* the visible console */
    for (int i=0;i<NVT;i++){ char p[16]; ksnprintf(p,sizeof p,"/dev/tty%d",i+1); vfs_mkdev(p,&tty_ops,(void*)(long)(101+i)); }
    vfs_mkdev("/dev/null",&null_ops,NULL);
    vfs_mkdev("/dev/zero",&zero_ops,NULL);
    vfs_mkdev("/dev/urandom",&rnd_ops,NULL);
    vfs_mkdev("/dev/events",&ev_ops,NULL);
    vfs_mkdev("/dev/fb0",&fb_ops,NULL);
    serial_enable_irq();
}
