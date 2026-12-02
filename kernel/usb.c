/* Nex USB: EHCI host controller (DMA queue heads / qTDs, async schedule for control transfers, periodic schedule for interrupt
   endpoints), BIOS->OS handoff, port reset, device + hub enumeration (with transaction-translator info for low/full speed devices behind
   high-speed hubs, e.g. the Intel integrated rate-matching hub), HID boot-protocol keyboard and mouse.
   Everything is polled from one kernel thread ("kusb"); DMA memory comes from kmalloc (identity mapped, below 4GB). Enabled with the
   kernel command line option "usb" (taking the controller over disables the BIOS's PS/2 emulation of USB keyboards). */
#include "kernel.h"
#if CONFIG_USB_EHCI

/* qTD: 13 dwords incl. the extended (high 32 bit) buffer pointers that a 64-bit-capable controller ALWAYS reads; padded to 64 bytes. Allocated 32-byte aligned. */
struct qtd { uint32_t next, alt; volatile uint32_t token; uint32_t buf[5]; uint32_t bufhi[5]; uint32_t pad[3]; };
struct qh  { uint32_t link, ch, caps, cur; struct qtd ov; uint32_t pad[4]; } __attribute__((aligned(32)));   /* overlay incl. extended pointers = dwords 4..16; 96 bytes */
#define LINK_T   1u
#define LINK_QH  2u

struct udev;
struct ehci {
    volatile uint8_t *cap; volatile uint32_t *op; int nports, idx; struct pcidev *pci;
    struct qh *ahead;                     /* async list head (reclamation head) */
    uint32_t *frame;                      /* periodic frame list: 1024 entries */
    struct qh *qh; struct qtd *qt;        /* scratch QH + qTDs for control transfers (DMA-aligned allocations) */
    uint8_t *setup, *dbuf;                /* DMA buffers */
    int nextaddr; struct qh *plist;       /* interrupt QHs (singly linked, head = frame[*]) */
};
struct udev { struct ehci *e; int addr, speed /*0 FS 1 LS 2 HS*/, maxp0, ttaddr, ttport, hub; };
struct hid { struct udev *d; struct ehci *e; int ep, maxp, proto, toggle, last_ok; struct qh *qh; struct qtd *qt; uint8_t *buf; uint8_t prev[8]; struct hid *next; };
static struct hid *hids; static int usb_chan;

static void *dma(uint32_t size, uint32_t align){
    uint8_t *p=kmalloc(size+align); if (!p) return NULL;
    uint32_t a=((uint32_t)p+align-1)&~(align-1); memset((void*)a,0,size); return (void*)a;
}
static void msleep(int ms){ int t=(ms+9)/10; if (t<1) t=1; current->wake_tick=ticks+t; sleep_on(&usb_chan); current->wake_tick=0; }
static void spin(int us){ for (volatile int i=0;i<us*30;i++); }
#define MB() asm volatile("":::"memory")

#define OPR(e,o)     ((e)->op[(o)>>2])
#define PORTSC(e,n)  ((e)->op[(0x44>>2)+(n)])

/* ------------------------------------------------------------------ control transfers */
static int ctrl(struct udev *d, uint8_t rt, uint8_t req, uint16_t val, uint16_t idx, void *buf, uint16_t len){
    struct ehci *e=d->e; int in=(rt&0x80)!=0;
    if (len>512) return -1;
    uint8_t *s=e->setup; s[0]=rt; s[1]=req; s[2]=val; s[3]=val>>8; s[4]=idx; s[5]=idx>>8; s[6]=len; s[7]=len>>8;
    if (len && !in) memcpy(e->dbuf,buf,len); else if (len) memset(e->dbuf,0,len);
    struct qtd *t0=&e->qt[0], *t1=&e->qt[1], *t2=&e->qt[2];
    memset(e->qt,0,4*sizeof(struct qtd));
    int n=0; struct qtd *last;
    t0->token=(8u<<16)|(2u<<8)|(3u<<10)|0x80; t0->buf[0]=(uint32_t)s; t0->alt=LINK_T;
    if (len){
        t0->next=(uint32_t)t1; t1->alt=LINK_T;
        t1->token=((uint32_t)len<<16)|((in?1u:0u)<<8)|(3u<<10)|0x80|(1u<<31); t1->buf[0]=(uint32_t)e->dbuf;
        t1->buf[1]=((uint32_t)e->dbuf+4096)&~0xFFFu;
        t1->next=(uint32_t)t2; n=1;
    } else t0->next=(uint32_t)t2;
    t2->alt=LINK_T; t2->next=LINK_T;
    t2->token=((in||!len ? 0u:1u)<<8)|(3u<<10)|0x80|(1u<<15)|(1u<<31); if (len && in) t2->token=(0u<<8)|(3u<<10)|0x80|(1u<<15)|(1u<<31);
    if (!len) t2->token=(1u<<8)|(3u<<10)|0x80|(1u<<15)|(1u<<31);        /* no data stage: status is IN */
    if (len && !in) t2->token=(1u<<8)|(3u<<10)|0x80|(1u<<15)|(1u<<31);  /* OUT data: status IN */
    last=t2;
    struct qh *q=e->qh; memset(q,0,sizeof *q);
    q->ch=(uint32_t)d->addr | (0u<<8) | ((uint32_t)d->speed==2?2u<<12:(d->speed==1?1u<<12:0)) | (1u<<14) | ((uint32_t)d->maxp0<<16) | (d->speed!=2?(1u<<27):0);
    q->caps=(1u<<30) | (d->speed!=2 ? ((uint32_t)d->ttaddr<<16)|((uint32_t)d->ttport<<23) : 0);
    q->ov.next=(uint32_t)t0; q->ov.alt=LINK_T;
    MB();
    q->link=e->ahead->link; MB(); e->ahead->link=(uint32_t)q|LINK_QH; MB();
    OPR(e,0)|=(1u<<5);                                 /* enable the async schedule only while it is non-empty (as Linux does) */
    for (int i=0;i<500 && !(OPR(e,4)&(1u<<15));i++) spin(20);
    if (!(OPR(e,4)&(1u<<15)) || (OPR(e,4)&(1u<<12))) klogf("[usb]   async schedule not running: usbcmd %08x usbsts %08x\n",OPR(e,0),OPR(e,4));
    uint32_t until=ticks+200; int err=0;
    for (;;){
        MB(); uint32_t tk=last->token; if (!(tk&0x80)) break;
        for (struct qtd *t=t0;t<=t2;t++) if (t->token&0x40){ err=1; break; }
        if (err || (int32_t)(ticks-until)>=0){ err=err?err:2; break; }
        spin(50);
    }
    e->ahead->link=q->link; MB();                      /* unlink, then wait for the async advance doorbell so the HC drops its cache */
    OPR(e,0)|=(1u<<6);
    for (int i=0;i<2000 && !(OPR(e,4)&(1u<<5));i++) spin(20);
    OPR(e,4)=(1u<<5);
    OPR(e,0)&=~(1u<<5);
    for (int i=0;i<500 && (OPR(e,4)&(1u<<15));i++) spin(20);
    if (err){ klogf("[usb]   control transfer %02x/%02x failed: %s (qtd tokens %08x %08x %08x, usbsts %08x)\n",rt,req,err==2?"timeout":"stall/error",t0->token,t1->token,t2->token,OPR(e,4)); (void)n; return -err; }
    if (len){ int got=len-((t1->token>>16)&0x7FFF); if (in) memcpy(buf,e->dbuf,len); return got; }
    return 0;
}

static int get_desc(struct udev *d, uint16_t type_idx, uint16_t idx, void *buf, uint16_t len){ return ctrl(d,0x80,6,type_idx,idx,buf,len); }

/* ------------------------------------------------------------------ HID */
static const uint16_t hid2set1[0x68]={
 0,0,0,0, 0x1E,0x30,0x2E,0x20,0x12,0x21,0x22,0x23,0x17,0x24,0x25,0x26,0x32,0x31,0x18,0x19,0x10,0x13,0x1F,0x14,0x16,0x2F,0x11,0x2D,0x15,0x2C,
 0x02,0x03,0x04,0x05,0x06,0x07,0x08,0x09,0x0A,0x0B, 0x1C,0x01,0x0E,0x0F,0x39,0x0C,0x0D,0x1A,0x1B,0x2B,0x2B,0x27,0x28,0x29,0x33,0x34,0x35,0x3A,
 0x3B,0x3C,0x3D,0x3E,0x3F,0x40,0x41,0x42,0x43,0x44,0x57,0x58, 0,0x46,0, 0x152,0x147,0x149,0x153,0x14F,0x151,0x14D,0x14B,0x150,0x148,
 0x45,0x135,0x37,0x4A,0x4E,0x11C,0x4F,0x50,0x51,0x4B,0x4C,0x4D,0x47,0x48,0x49,0x52,0x53,0,0,0};
static void hid_key(int usage, int press){
    if (usage<=0 || usage>=0x68) return; uint16_t c=hid2set1[usage]; if (!c) return;
    kbd_event(c&0xFF,(c>>8)&1,press);
}
static void hid_kbd_report(struct hid *h, const uint8_t *r){
    static const uint16_t mods[8]={0x1D,0x2A,0x38,0x15B,0x11D,0x36,0x138,0x15C};
    for (int i=0;i<8;i++){ int o=(h->prev[0]>>i)&1, n=(r[0]>>i)&1; if (o!=n) kbd_event(mods[i]&0xFF,(mods[i]>>8)&1,n); }
    for (int i=2;i<8;i++){ int u=h->prev[i]; if (u>3){ int still=0; for (int j=2;j<8;j++) if (r[j]==u) still=1; if (!still) hid_key(u,0); } }
    for (int i=2;i<8;i++){ int u=r[i]; if (u>3){ int had=0; for (int j=2;j<8;j++) if (h->prev[j]==u) had=1; if (!had) hid_key(u,1); } }
    memcpy(h->prev,r,8);
}
static void hid_mouse_report(struct hid *h, const uint8_t *r, int len){
    int8_t dx=r[1], dy=len>2?r[2]:0, wh=len>3?r[3]:0;
    if (dx) evq_push(2,0,dx);
    if (dy) evq_push(2,1,dy);
    if (wh) evq_push(2,8,wh);
    for (int i=0;i<3;i++) if (((r[0]^h->prev[0])>>i)&1) evq_push(1,0x110+i,(r[0]>>i)&1);
    h->prev[0]=r[0];
}
static void hid_arm(struct hid *h){
    struct qtd *t=h->qt; memset(t,0,sizeof *t);
    t->next=LINK_T; t->alt=LINK_T; t->token=(8u<<16)|(1u<<8)|(3u<<10)|0x80|((uint32_t)h->toggle<<31); t->buf[0]=(uint32_t)h->buf;
    memset(h->buf,0,8); MB();
    h->qh->ov.next=(uint32_t)t; h->qh->ov.alt=LINK_T; h->qh->ov.token=0; MB();
}
static void hid_poll(void){
    for (struct hid *h=hids;h;h=h->next){
        uint32_t tk=h->qt->token;
        if (tk&0x80) continue;                                   /* still NAKing: nothing new */
        if (tk&0x7C){ h->toggle=(tk>>31)&1; hid_arm(h); continue; }       /* keep the toggle the HC wrote back */       /* error/halt: re-arm */
        int got=8-((tk>>16)&0x7FFF); h->toggle^=1;
        if (h->proto==1) hid_kbd_report(h,h->buf); else hid_mouse_report(h,h->buf,got);
        hid_arm(h);
    }
}
static int hid_start(struct udev *d, int iface, int proto, int ep, int maxp, int interval){
    struct ehci *e=d->e; struct hid *h=kmalloc(sizeof *h); if (!h) return -1; memset(h,0,sizeof *h);
    h->d=d; h->e=e; h->ep=ep&15; h->maxp=maxp; h->proto=proto;
    h->qh=dma(sizeof(struct qh),32); h->qt=dma(sizeof(struct qtd),32); h->buf=dma(16,16); if (!h->qh||!h->qt||!h->buf) return -1;
    ctrl(d,0x21,0x0B,0,iface,0,0);                               /* SET_PROTOCOL: boot */
    ctrl(d,0x21,0x0A,0,iface,0,0);                               /* SET_IDLE: only on change */
    struct qh *q=h->qh;
    q->ch=(uint32_t)d->addr|((uint32_t)h->ep<<8)|((d->speed==2?2u:d->speed==1?1u:0u)<<12)|(1u<<14)|((uint32_t)(maxp&0x7FF)<<16);
    if (d->speed==2) q->caps=(1u<<30)|0x01;                      /* HS: start every microframe 0 -> polled every frame */
    else q->caps=(1u<<30)|((uint32_t)d->ttaddr<<16)|((uint32_t)d->ttport<<23)|0x01|(0x1Cu<<8);   /* split: SSPLIT in uframe 0, CSPLIT in 2,3,4 */
    q->link=LINK_T; q->cur=0; q->ov.alt=LINK_T; q->ov.next=LINK_T;
    hid_arm(h);
    q->link=e->plist?((uint32_t)e->plist|LINK_QH):LINK_T; e->plist=q; MB();
    for (int i=0;i<1024;i++) e->frame[i]=(uint32_t)q|LINK_QH;
    h->next=hids; hids=h;
    klogf("[usb]   HID %s on addr %d ep %d maxpkt %d interval %d (%s speed%s)\n",proto==1?"keyboard":"mouse",d->addr,h->ep,maxp,interval,
          d->speed==2?"high":d->speed==1?"low":"full",d->speed!=2?", via transaction translator":"");
    (void)interval; return 0;
}

/* ------------------------------------------------------------------ enumeration */
static int enum_dev(struct ehci *e, int speed, int ttaddr, int ttport, int depth, int hubaddr_for_log);
static void hub_ports(struct udev *d, int depth){
    uint8_t b[16]; if (ctrl(d,0xA0,6,0x2900,0,b,8)<8){ klogf("[usb]   hub descriptor read failed\n"); return; }
    int np=b[2]; if (np>8) np=8; int pg=b[5]*2; if (pg<20) pg=20;
    klogf("[usb]   hub at addr %d: %d ports, power-on-to-good %d ms%s\n",d->addr,np,pg,d->speed==2?" (high speed, acts as transaction translator)":"");
    for (int p=1;p<=np;p++) ctrl(d,0x23,3,8,p,0,0);              /* SET_FEATURE PORT_POWER */
    msleep(pg+60);
    for (int p=1;p<=np;p++){
        uint8_t st[4]; if (ctrl(d,0xA3,0,0,p,st,4)<4) continue;
        uint16_t ps=st[0]|(st[1]<<8);
        if (!(ps&1)) continue;
        klogf("[usb]   hub port %d: connected (status %04x)\n",p,ps);
        msleep(100);
        ctrl(d,0x23,3,4,p,0,0);                                  /* PORT_RESET */
        int ok=0; for (int i=0;i<50;i++){ msleep(20); if (ctrl(d,0xA3,0,0,p,st,4)>=4 && (st[2]&0x10)){ ok=1; break; } }
        ctrl(d,0x23,1,20,p,0,0); ctrl(d,0x23,1,16,p,0,0);        /* clear C_PORT_RESET, C_PORT_CONNECTION */
        ps=st[0]|(st[1]<<8);
        if (!ok || !(ps&2)){ klogf("[usb]   hub port %d: reset failed (status %04x)\n",p,ps); continue; }
        int sp=(ps&0x200)?1:((ps&0x400)?2:0);
        msleep(20);
        int tta, ttp;
        if (d->speed==2){ tta=d->addr; ttp=p; } else { tta=d->ttaddr; ttp=d->ttport; }
        enum_dev(d->e,sp,tta,ttp,depth+1,d->addr);
    }
}
static int enum_dev(struct ehci *e, int speed, int ttaddr, int ttport, int depth, int hubaddr){
    (void)hubaddr; if (depth>4) return -1;
    struct udev *d=kmalloc(sizeof *d); if (!d) return -1; memset(d,0,sizeof *d);
    d->e=e; d->speed=speed; d->maxp0=speed==2?64:8; d->ttaddr=ttaddr; d->ttport=ttport; d->addr=0;
    uint8_t dd[18]; uint8_t cfg[256];
    int r=get_desc(d,0x0100,0,dd,8);
    if (r<8){ klogf("[usb]   GET_DESCRIPTOR(device) failed (%d)\n",r); return -1; }
    d->maxp0=dd[7]?dd[7]:8;
    int a=++e->nextaddr; if (a>127) return -1;
    if (ctrl(d,0x00,5,a,0,0,0)<0){ klogf("[usb]   SET_ADDRESS failed\n"); return -1; }
    msleep(10); d->addr=a;
    if (get_desc(d,0x0100,0,dd,18)<18){ klogf("[usb]   full device descriptor failed\n"); return -1; }
    klogf("[usb] device addr %d: %04x:%04x class %02x/%02x/%02x, %s speed, ep0 maxpkt %d%s\n",a,dd[8]|(dd[9]<<8),dd[10]|(dd[11]<<8),dd[4],dd[5],dd[6],
          speed==2?"high":speed==1?"low":"full",d->maxp0,speed!=2?" (behind TT)":"");
    if (get_desc(d,0x0200,0,cfg,9)<9){ klogf("[usb]   config descriptor failed\n"); return -1; }
    int tl=cfg[2]|(cfg[3]<<8); if (tl>255) tl=255;
    if (get_desc(d,0x0200,0,cfg,tl)<tl){ klogf("[usb]   full config descriptor failed\n"); return -1; }
    if (ctrl(d,0x00,9,cfg[5],0,0,0)<0){ klogf("[usb]   SET_CONFIGURATION failed\n"); return -1; }
    if (dd[4]==9){ hub_ports(d,depth); return 0; }
    int iface=-1, proto=0, ok=0;
    for (int i=0;i+1<tl && cfg[i];i+=cfg[i]){
        if (cfg[i+1]==4){ iface=cfg[i+2]; proto=(cfg[i+5]==3 && cfg[i+6]==1)?cfg[i+7]:0; }
        else if (cfg[i+1]==5 && proto && (cfg[i+2]&0x80) && (cfg[i+3]&3)==3 && !ok){
            if (hid_start(d,iface,proto,cfg[i+2],cfg[i+4]|(cfg[i+5]<<8),cfg[i+6])==0) ok=1;
        }
    }
    if (!ok) klogf("[usb]   no HID boot keyboard/mouse interface (class %02x) - ignored\n",dd[4]);
    return 0;
}

/* ------------------------------------------------------------------ controller */
static int ehci_init(struct pcidev *p, int idx){
    uint32_t bar=p->bar[0]; if ((bar&1) || !(bar&~0xFu)) return -1;
    struct ehci *e=kmalloc(sizeof *e); if (!e) return -1; memset(e,0,sizeof *e); e->idx=idx; e->pci=p;
    uint32_t c=pci_read(p->bus,p->dev,p->fn,4); pci_write(p->bus,p->dev,p->fn,4,(c|6)&~0x400u);   /* memory space + bus master */
    e->cap=(volatile uint8_t*)ioremap(bar&~0xFu);
    uint32_t hcs=*(volatile uint32_t*)(e->cap+4), hcc=*(volatile uint32_t*)(e->cap+8);
    int caplen=e->cap[0]; e->op=(volatile uint32_t*)(e->cap+caplen); e->nports=hcs&15;
    klogf("[usb] EHCI #%d at %02x:%02x.%d mmio %08x: version %x.%02x, %d ports, %d companion controller(s), 64-bit DMA %s\n",idx,p->bus,p->dev,p->fn,bar&~0xFu,
          e->cap[3],e->cap[2],e->nports,(hcs>>12)&15,(hcc&1)?"capable":"no");
    /* BIOS -> OS ownership handoff (USB legacy support capability) */
    for (int eecp=(hcc>>8)&0xFF; eecp>=0x40;){
        uint32_t v=pci_read(p->bus,p->dev,p->fn,eecp);
        if ((v&0xFF)==1){
            klogf("[usb]   legacy support at cfg %02x: %08x (BIOS owned=%d)\n",eecp,v,(v>>16)&1);
            pci_write(p->bus,p->dev,p->fn,eecp,v|(1u<<24));
            int i; for (i=0;i<100;i++){ if (!((pci_read(p->bus,p->dev,p->fn,eecp)>>16)&1)) break; msleep(10); }
            klogf("[usb]   handoff: legacy support register now %08x%s\n",pci_read(p->bus,p->dev,p->fn,eecp),i==100?" - BIOS did not release the controller, taking it anyway":"");
            pci_write(p->bus,p->dev,p->fn,eecp+4,0);                      /* disable SMIs */
            pci_write(p->bus,p->dev,p->fn,eecp+4,0xE0000000u);            /* ack leftover status */
        }
        eecp=(v>>8)&0xFF; if (!eecp) break;
    }
    OPR(e,0)&=~1u;                                                         /* stop */
    for (int i=0;i<100 && !(OPR(e,4)&(1u<<12));i++) msleep(1);
    OPR(e,0)|=2u;                                                          /* HCRESET */
    int i; for (i=0;i<100 && (OPR(e,0)&2);i++) msleep(10);
    if (i==100){ klogf("[usb]   controller reset timed out\n"); return -1; }
    OPR(e,8)=0;                                                            /* no interrupts: everything is polled */
    OPR(e,0x10)=0;                                                         /* 4G segment 0 */
    e->ahead=dma(sizeof(struct qh),32); e->qh=dma(sizeof(struct qh),32); e->qt=dma(4*sizeof(struct qtd),32); e->setup=dma(16,16); e->dbuf=dma(1024,16);
    e->frame=dma(4096,4096); if (!e->ahead||!e->qh||!e->qt||!e->setup||!e->dbuf||!e->frame) return -1;
    e->ahead->link=(uint32_t)e->ahead|LINK_QH; e->ahead->ch=(1u<<15)|(2u<<12);   /* H bit: head of reclamation list */
    e->ahead->caps=(1u<<30); e->ahead->ov.next=LINK_T; e->ahead->ov.alt=LINK_T; e->ahead->ov.token=0x40;   /* halted: never executes */
    for (int k=0;k<1024;k++) e->frame[k]=LINK_T;
    OPR(e,0x14)=(uint32_t)e->frame; OPR(e,0x18)=(uint32_t)e->ahead;
    OPR(e,0)=(8u<<16)|(1u<<4)|1u;                                          /* threshold 8 uframes | PSE | RUN (frame list size 1024); ASE only during control transfers */
    for (i=0;i<100 && (OPR(e,4)&(1u<<12));i++) msleep(1);
    klogf("[usb]   started: usbcmd %08x usbsts %08x frame list %08x async head %08x\n",OPR(e,0),OPR(e,4),(uint32_t)e->frame,(uint32_t)e->ahead);
    OPR(e,0x40)=1;                                                         /* CONFIGFLAG: route all ports to EHCI */
    klogf("[usb]   after CONFIGFLAG: usbcmd %08x usbsts %08x\n",OPR(e,0),OPR(e,4));
    msleep(20);
    klogf("[usb]   +20ms: usbcmd %08x usbsts %08x\n",OPR(e,0),OPR(e,4));
    if (hcs&0x10) for (int n=0;n<e->nports;n++) PORTSC(e,n)=PORTSC(e,n)|(1u<<12);   /* port power */
    msleep(120);
    for (int n=0;n<e->nports;n++){
        uint32_t v=PORTSC(e,n);
        if (!(v&1)){ continue; }
        klogf("[usb] root port %d: connected (portsc %08x, line state %d)\n",n+1,v,(v>>10)&3);
        if (((v>>10)&3)==1){ klogf("[usb]   low-speed device: handing port to companion controller\n"); PORTSC(e,n)=(v&~0x2Au)|(1u<<13); continue; }
        uint32_t base=v&~((1u<<1)|(1u<<3)|(1u<<5));
        PORTSC(e,n)=(base&~4u)|(1u<<8); msleep(60); PORTSC(e,n)=base&~(1u<<8)&~4u;
        for (i=0;i<50 && (PORTSC(e,n)&(1u<<8));i++) msleep(2);
        msleep(10); v=PORTSC(e,n);
        if (!(v&4)){ klogf("[usb]   port %d not enabled after reset (full-speed device, needs companion controller) portsc %08x\n",n+1,v); PORTSC(e,n)=(v&~0x2Au)|(1u<<13); continue; }
        klogf("[usb]   port %d enabled: high speed\n",n+1);
        enum_dev(e,2,0,0,0,0);
    }
    return 0;
}
static void usb_thread(void){
    int n=0;
    for (int i=0;i<pci_ndevs;i++){
        struct pcidev *p=&pci_devs[i];
        if ((p->cls>>8)==0x0C0320 && p->hdr==0){ if (ehci_init(p,n)==0) n++; }
        else if ((p->cls>>8)==0x0C0300 || (p->cls>>8)==0x0C0310 || (p->cls>>8)==0x0C0330)
            klogf("[usb] %s controller at %02x:%02x.%d (%04x:%04x) not supported\n",(p->cls>>8)==0x0C0300?"UHCI":(p->cls>>8)==0x0C0310?"OHCI":"xHCI",p->bus,p->dev,p->fn,p->vid,p->did);
    }
    klogf("[usb] %d EHCI controller(s) initialised, %s HID device(s) found\n",n,hids?"some":"no");
    for (;;){ hid_poll(); msleep(8); }
}
void usb_start(void){ task_kthread(usb_thread,"kusb"); }

#else
void usb_start(void){}
#endif
