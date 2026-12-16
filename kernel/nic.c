/* Nex NIC drivers: RTL8139, Intel e1000/e1000e (legacy descriptors), Realtek RTL8168/8169, AMD PCnet32, virtio-net (legacy).
   Interface to the network stack: nic_probe / nic_tx / nic_rx_poll / nic_irq_ack.
   DMA buffers are kmalloc()ed: the kernel heap is identity mapped, so virtual == physical. */
#include "kernel.h"

struct nic_drv {
    const char *name;
    int (*init)(struct pcidev *p, uint8_t *mac);
    int (*tx)(const uint8_t *f, int len);
    void (*rx)(void (*cb)(const uint8_t*,int));
    void (*ack)(void);
};
static const struct nic_drv *drv;
static struct pcidev *dev;

static void *dma_alloc(uint32_t size, uint32_t align){
    uint8_t *p=kmalloc(size+align); if (!p) return NULL;
    uint32_t a=((uint32_t)p+align-1)&~(align-1); memset((void*)a,0,size); return (void*)a;
}
static void pci_enable(struct pcidev *p, int mem, int io){
    uint32_t c=pci_read(p->bus,p->dev,p->fn,4); c|=4; if (mem) c|=2; if (io) c|=1; c&=~0x400u;   /* bus master, mem/io, INTx on */
    pci_write(p->bus,p->dev,p->fn,4,c);
}
static void udelay(int n){ for (volatile int i=0;i<n*40;i++); }
#define MB() asm volatile("":::"memory")

#if CONFIG_NIC_RTL8139
/* ============================== RTL8139 ============================== */
static uint16_t r_io; static uint8_t *r_rx; static uint32_t r_off; static int r_cur; static uint8_t *r_tx[4];
static int rtl8139_init(struct pcidev *p, uint8_t *mac){
    pci_enable(p,0,1); r_io=p->bar[0]&~3u; if (!r_io) return -1;
    outb(r_io+0x52,0); outb(r_io+0x37,0x10); for (int i=0;i<10000 && (inb(r_io+0x37)&0x10);i++);
    for (int i=0;i<6;i++) mac[i]=inb(r_io+i);
    r_rx=kmalloc(8192+16+1536+16); if(!r_rx) return -1; memset(r_rx,0,8192+16+1536);
    for (int i=0;i<4;i++){ r_tx[i]=kmalloc(1792); if(!r_tx[i]) return -1; }
    outl(r_io+0x30,(uint32_t)r_rx); outw(r_io+0x3C,0x0005); outl(r_io+0x44,0x0F|(1<<7));
    outb(r_io+0x37,0x0C); outl(r_io+0x40,0x03000700);
    return 0;
}
static int rtl8139_tx(const uint8_t *f,int len){
    if (len<60){ memset(r_tx[r_cur]+len,0,60-len); }
    memcpy(r_tx[r_cur],f,len); int l=len<60?60:len;
    for (int i=0;i<200000 && !(inl(r_io+0x10+r_cur*4)&0x2000);i++);
    outl(r_io+0x20+r_cur*4,(uint32_t)r_tx[r_cur]); outl(r_io+0x10+r_cur*4,l); r_cur=(r_cur+1)&3; return 0;
}
static void rtl8139_rx(void (*cb)(const uint8_t*,int)){
    while (!(inb(r_io+0x37)&1)){
        uint8_t *h=r_rx+r_off; uint16_t st=*(uint16_t*)h, len=*(uint16_t*)(h+2);
        if (!(st&1) || len<18 || len>1600){ outb(r_io+0x37,0x04); outb(r_io+0x37,0x0C); outl(r_io+0x30,(uint32_t)r_rx); r_off=0; outw(r_io+0x38,0xFFF0); outl(r_io+0x44,0x0F|(1<<7)); break; }
        cb(h+4,len-4);
        r_off=(r_off+len+4+3)&~3u; r_off%=8192; outw(r_io+0x38,(uint16_t)(r_off-16));
    }
}
static void rtl8139_ack(void){ uint16_t st=inw(r_io+0x3E); outw(r_io+0x3E,st); }

#endif
#if CONFIG_NIC_E1000
/* ============================== Intel e1000 / e1000e ============================== */
#define E_NRX 32
#define E_NTX 16
struct e_desc { uint32_t lo, hi; uint16_t len; uint8_t cso, cmd, status, css; uint16_t special; };
static volatile uint8_t *e_mm; static struct e_desc *e_rx, *e_tx; static uint8_t *e_rxb[E_NRX], *e_txb[E_NTX]; static int e_rcur, e_tcur;
static inline uint32_t er(uint32_t o){ return *(volatile uint32_t*)(e_mm+o); }
static inline void ew(uint32_t o,uint32_t v){ *(volatile uint32_t*)(e_mm+o)=v; }
static int e_pch;                                         /* ICH/PCH integrated MAC (82566..I219): shares the PHY with the management engine */
static int e_is_pch(uint16_t d){
    switch (d){
    case 0x1049: case 0x104A: case 0x104B: case 0x104C: case 0x104D: case 0x10BD: case 0x10BF: case 0x10C0: case 0x10C2: case 0x10C3:   /* 82566, 82567 */
    case 0x10CB: case 0x10CD: case 0x10CE: case 0x10DE: case 0x10DF: case 0x10E5: case 0x294C: case 0x10F5: case 0x10EA:                 /* ICH9/ICH10 */
    case 0x1502: case 0x1503: case 0x153A: case 0x153B: case 0x155A: case 0x1559: case 0x15A0: case 0x15A1: case 0x15A2: case 0x15A3:      /* 82579, I217, I218 */
    case 0x156F: case 0x1570: case 0x15B7: case 0x15B8: case 0x15B9: case 0x15BB: case 0x15BC: case 0x15BD: case 0x15BE:                 /* I219 (Skylake) */
    case 0x15D6: case 0x15D7: case 0x15D8: case 0x15E3: return 1;                                                                        /* I219 (Kaby Lake, Cannon Lake) */
    }
    return 0;
}
static void e_dump(const char *why){
    klogf("[net] e1000 %s: STATUS %08x CTRL %08x CTRL_EXT %08x RCTL %08x TCTL %08x FWSM %08x EXTCNF %08x ICR %08x\n",why,er(0x08),er(0x00),er(0x18),er(0x100),er(0x400),er(0x5B54),er(0xF00),er(0xC0));
}
static int e1000_init(struct pcidev *p, uint8_t *mac){
    uint32_t b=p->bar[0]; if ((b&1) || !(b&~0xFu)) return -1;
    if (((b>>1)&3)==2 && p->bar[1]) return -1;               /* 64-bit BAR above 4GB: unsupported */
    pci_enable(p,1,0); e_mm=(volatile uint8_t*)ioremap(b&~0xFu);
    e_pch=e_is_pch(p->did);
    ew(0xD8,0xFFFFFFFF);                                      /* IMC: mask everything */
    ew(0x100,0); ew(0x400,0);                                 /* RCTL/TCTL off */
    if (e_pch){                                               /* the PHY is shared with the management engine: take the software flag first */
        int got=0; for (int i=0;i<1000 && !got;i++){ ew(0xF00,er(0xF00)|(1u<<5)); if (er(0xF00)&(1u<<5)) got=1; else udelay(1000); }
        klogf("[net] %04x:%04x PCH MAC: software flag %s, FWSM %08x\n",p->vid,p->did,got?"acquired":"NOT acquired (the management engine holds the PHY)",er(0x5B54));
    }
    ew(0x000,er(0x000)|(1u<<26)); udelay(20000);              /* CTRL.RST */
    for (int i=0;i<1000 && (er(0x000)&(1u<<26));i++) udelay(100);
    if (e_pch){                                               /* wait for the NVM/PHY configuration to finish, then give the flag back */
        int ok=0; for (int i=0;i<200 && !ok;i++){ if (er(0x08)&(1u<<9)) ok=1; else udelay(1000); }
        ew(0x08,er(0x08)&~(1u<<9)); ew(0xF00,er(0xF00)&~(1u<<5));
        klogf("[net] reset done, LAN_INIT_DONE %s\n",ok?"seen":"not seen");
    }
    ew(0xD8,0xFFFFFFFF); (void)er(0xC0);
    ew(0x000,(er(0x000)|(1u<<6)|(1u<<5))&~((1u<<3)|(1u<<31)|(1u<<30)|(1u<<7)));   /* SLU | ASDE, no LRST/VME/PHY_RST */
    uint32_t lo=er(0x5400), hi=er(0x5404);
    if (!lo && !(hi&0xFFFF)){                                 /* not loaded: read EEPROM words 0..2 */
        for (int w=0;w<3;w++){ ew(0x14,1|(w<<8)); uint32_t v=0; for (int i=0;i<1000;i++){ v=er(0x14); if (v&0x10) break; udelay(10); }
            mac[w*2]=(v>>16)&0xFF; mac[w*2+1]=(v>>24)&0xFF; }
        lo=mac[0]|(mac[1]<<8)|(mac[2]<<16)|((uint32_t)mac[3]<<24); hi=mac[4]|(mac[5]<<8);
    }
    mac[0]=lo; mac[1]=lo>>8; mac[2]=lo>>16; mac[3]=lo>>24; mac[4]=hi; mac[5]=hi>>8;
    if (!(mac[0]|mac[1]|mac[2]|mac[3]|mac[4]|mac[5])) return -1;
    ew(0x5400,lo); ew(0x5404,(hi&0xFFFF)|0x80000000u);        /* RAL0/RAH0 with AV */
    for (int i=0;i<128;i++) ew(0x5200+i*4,0);                 /* MTA */
    e_rx=dma_alloc(E_NRX*16,16); e_tx=dma_alloc(E_NTX*16,16); if (!e_rx||!e_tx) return -1;
    for (int i=0;i<E_NRX;i++){ e_rxb[i]=dma_alloc(2048,16); if(!e_rxb[i]) return -1; e_rx[i].lo=(uint32_t)e_rxb[i]; }
    for (int i=0;i<E_NTX;i++){ e_txb[i]=dma_alloc(2048,16); if(!e_txb[i]) return -1; e_tx[i].lo=(uint32_t)e_txb[i]; e_tx[i].status=1; }
    ew(0x2800,(uint32_t)e_rx); ew(0x2804,0); ew(0x2808,E_NRX*16); ew(0x2810,0); ew(0x2818,E_NRX-1);
    ew(0x3800,(uint32_t)e_tx); ew(0x3804,0); ew(0x3808,E_NTX*16); ew(0x3810,0); ew(0x3818,0);
    if (e_pch){                                               /* e1000_initialize_hw_bits_ich8lan() + descriptor write-back policy */
        ew(0x18,er(0x18)|(1u<<22));
        ew(0x3828,(er(0x3828)&~0x3F3F3F3Fu)|0x0101001F|(1u<<22));   /* TXDCTL0: granularity=desc, WTHRESH 1, PTHRESH 31 */
        ew(0x3928,(er(0x3928)&~0x3F3F3F3Fu)|0x0101001F|(1u<<22));
        uint32_t t0=er(0x3840)|(1u<<23)|(1u<<24)|(1u<<26)|(1u<<27); t0=(er(0x400)&0x10000000u)?(t0&~(1u<<28)):(t0|(1u<<28)); ew(0x3840,t0);
        uint32_t t1=er(0x3940)|(1u<<24)|(1u<<26)|(1u<<30); t1=(er(0x400)&0x10000000u)?(t1&~(1u<<28)):(t1|(1u<<28)); ew(0x3940,t1);
        ew(0x5008,er(0x5008)|(1u<<6)|(1u<<7));                       /* RFCTL: NFS write/read workaround off */
    }
    ew(0x410,0x0060200A);                                     /* TIPG */
    ew(0x100,(1<<1)|(1<<15)|(1<<26));                         /* RCTL: EN | BAM | SECRC, 2048 byte buffers */
    ew(0x400,(1<<1)|(1<<3)|(0x0F<<4)|(0x40<<12));             /* TCTL: EN | PSP | CT | COLD */
    ew(0xD0,0x04|0x10|0x80);                                  /* IMS: LSC | RXDMT0 | RXT0 */
    e_rcur=e_tcur=0;
    /* link: tell the user what the MAC/PHY say, it is the first thing to look at when a machine has no network */
    int up=0; for (int i=0;i<3000 && !up;i++){ if (er(0x08)&2) up=1; else udelay(1000); }
    uint32_t st=er(0x08);
    klogf("[net] link %s%s (STATUS %08x)\n",up?"up, ":"DOWN after 3 s",up?(((st>>6)&3)==2?"1000 Mb/s":((st>>6)&3)==1?"100 Mb/s":"10 Mb/s"):"",st);
    if (!up) e_dump("no link");
    return 0;
}
static int e1000_tx(const uint8_t *f,int len){
    struct e_desc *d=&e_tx[e_tcur];
    for (int i=0;i<100000 && !(d->status&1);i++) udelay(1);
    if (len>1514) len=1514; memcpy(e_txb[e_tcur],f,len);
    d->len=len; d->cmd=0x0B; d->status=0; MB();               /* EOP | IFCS | RS */
    e_tcur=(e_tcur+1)%E_NTX; ew(0x3818,e_tcur); return 0;
}
static void e1000_rx(void (*cb)(const uint8_t*,int)){
    for (;;){
        struct e_desc *d=&e_rx[e_rcur]; if (!(d->status&1)) break;
        if ((d->status&2) && !d->css) { if (d->len>=14 && d->len<=1600) cb(e_rxb[e_rcur],d->len); }
        d->status=0; MB(); ew(0x2818,e_rcur); e_rcur=(e_rcur+1)%E_NRX;
    }
}
static void e1000_ack(void){ uint32_t icr=er(0xC0); if (icr&4) klogf("[net] link %s (STATUS %08x)\n",(er(0x08)&2)?"up":"down",er(0x08)); }

#endif
#if CONFIG_NIC_RTL8169
/* ============================== Realtek RTL8168 / RTL8169 / RTL810x ============================== */
#define T_N 16
struct t_desc { uint32_t opts1, opts2, lo, hi; };
static uint16_t t_io; static struct t_desc *t_rx, *t_tx; static uint8_t *t_rxb[T_N], *t_txb[T_N]; static int t_rcur, t_tcur;
static int rtl8169_init(struct pcidev *p, uint8_t *mac){
    uint32_t b=p->bar[0]; int mmio_only=0;
    if (!(b&1)){ b=p->bar[2]; if (!(b&1)) mmio_only=1; }
    if (mmio_only) return -1;                                  /* port I/O window only (all 8168/8169 have one) */
    pci_enable(p,0,1); t_io=b&~3u;
    outb(t_io+0x37,0x10); for (int i=0;i<10000 && (inb(t_io+0x37)&0x10);i++) udelay(10);
    for (int i=0;i<6;i++) mac[i]=inb(t_io+i);
    t_rx=dma_alloc(T_N*16,256); t_tx=dma_alloc(T_N*16,256); if(!t_rx||!t_tx) return -1;
    for (int i=0;i<T_N;i++){
        t_rxb[i]=dma_alloc(2048,16); t_txb[i]=dma_alloc(2048,16); if(!t_rxb[i]||!t_txb[i]) return -1;
        t_rx[i].lo=(uint32_t)t_rxb[i]; t_rx[i].opts1=0x80000000u|2048|(i==T_N-1?0x40000000u:0);
        t_tx[i].lo=(uint32_t)t_txb[i]; t_tx[i].opts1=(i==T_N-1?0x40000000u:0);
    }
    outb(t_io+0x50,0xC0);                                      /* unlock config registers */
    outb(t_io+0x37,0x0C);                                      /* RE | TE */
    outw(t_io+0xDA,0x1FFF); outb(t_io+0xEC,0x3B);              /* max RX/TX size */
    outl(t_io+0x20,(uint32_t)t_tx); outl(t_io+0x24,0);
    outl(t_io+0xE4,(uint32_t)t_rx); outl(t_io+0xE8,0);
    outl(t_io+0x44,0xE70E);                                    /* RCR: no FIFO threshold, unlimited DMA, broadcast+multicast+unicast */
    outl(t_io+0x40,0x03000700);                                /* TCR: unlimited DMA, standard IFG */
    outw(t_io+0x3C,0x0005|0x0010);                             /* IMR: ROK | TOK | RDU */
    outb(t_io+0x50,0x00);
    t_rcur=t_tcur=0; return 0;
}
static int rtl8169_tx(const uint8_t *f,int len){
    struct t_desc *d=&t_tx[t_tcur];
    for (int i=0;i<100000 && (d->opts1&0x80000000u);i++) udelay(1);
    if (len>1514) len=1514; if (len<60){ memset(t_txb[t_tcur]+len,0,60-len); } memcpy(t_txb[t_tcur],f,len); if (len<60) len=60;
    d->opts2=0; MB();
    d->opts1=0x80000000u|0x20000000u|0x10000000u|(t_tcur==T_N-1?0x40000000u:0)|len; MB();
    outb(t_io+0x38,0x40);                                      /* TxPoll: normal priority queue */
    t_tcur=(t_tcur+1)%T_N; return 0;
}
static void rtl8169_rx(void (*cb)(const uint8_t*,int)){
    for (;;){
        struct t_desc *d=&t_rx[t_rcur]; uint32_t o=d->opts1; if (o&0x80000000u) break;
        int len=(o&0x3FFF); if (!(o&0x00200000u) && len>=18+4 && len<=1600+4) cb(t_rxb[t_rcur],len-4);
        d->opts2=0; MB(); d->opts1=0x80000000u|2048|(t_rcur==T_N-1?0x40000000u:0);
        t_rcur=(t_rcur+1)%T_N;
    }
}
static void rtl8169_ack(void){ uint16_t s=inw(t_io+0x3E); outw(t_io+0x3E,s); }

#endif
#if CONFIG_NIC_PCNET
/* ============================== AMD PCnet32 (VirtualBox default NIC) ============================== */
#define P_N 16
static uint16_t p_io; static uint32_t *p_rx, *p_tx; static uint8_t *p_rxb[P_N], *p_txb[P_N]; static int p_rcur, p_tcur;
static uint32_t p_rcsr(int i){ outl(p_io+0x14,i); return inl(p_io+0x10); }
static void p_wcsr(int i,uint32_t v){ outl(p_io+0x14,i); outl(p_io+0x10,v); }
static void p_wbcr(int i,uint32_t v){ outl(p_io+0x14,i); outl(p_io+0x1C,v); }
static uint32_t p_rbcr(int i){ outl(p_io+0x14,i); return inl(p_io+0x1C); }
static int pcnet_init(struct pcidev *p, uint8_t *mac){
    pci_enable(p,0,1); p_io=p->bar[0]&~3u; if (!p_io) return -1;
    for (int i=0;i<6;i++) mac[i]=inb(p_io+i);
    outl(p_io+0x10,0);                                         /* any dword write to RDP selects 32-bit DWIO */
    (void)inl(p_io+0x18); inw(p_io+0x14); udelay(5000);        /* RESET */
    outl(p_io+0x10,0);
    p_wcsr(0,4);                                               /* STOP */
    p_wbcr(20,2);                                              /* software style 2: 32-bit descriptors (PCnet-PCI II) */
    p_wbcr(2,p_rbcr(2)|2);                                     /* ASEL: auto media select */
    uint32_t *ib=dma_alloc(32,16); p_rx=dma_alloc(P_N*16,16); p_tx=dma_alloc(P_N*16,16); if(!ib||!p_rx||!p_tx) return -1;
    for (int i=0;i<P_N;i++){
        p_rxb[i]=dma_alloc(2048,16); p_txb[i]=dma_alloc(2048,16); if(!p_rxb[i]||!p_txb[i]) return -1;
        p_rx[i*4]=(uint32_t)p_rxb[i]; p_rx[i*4+1]=0x80000000u|(0xF000|((-2048)&0xFFF));
        p_tx[i*4]=(uint32_t)p_txb[i]; p_tx[i*4+1]=0;
    }
    uint8_t *b=(uint8_t*)ib;                                   /* init block, style 2 */
    ((uint16_t*)b)[0]=0;                                       /* mode = 0 */
    b[2]=0x40; b[3]=0x40;                                      /* RLEN=4 (16 descriptors) in bits 7:4, TLEN=4 */
    for (int i=0;i<6;i++) b[4+i]=mac[i];
    ib[3]=0xFFFFFFFFu; ib[4]=0xFFFFFFFFu;                      /* logical address filter: accept all multicast */
    ib[5]=(uint32_t)p_rx; ib[6]=(uint32_t)p_tx;
    p_wcsr(1,(uint32_t)ib&0xFFFF); p_wcsr(2,(uint32_t)ib>>16);
    p_wcsr(4,0x0915); p_wcsr(3,0x5F00);                        /* auto-pad TX, mask all interrupt sources except what we ack */
    p_wcsr(0,1);                                               /* INIT */
    for (int i=0;i<1000 && !(p_rcsr(0)&0x100);i++) udelay(100);
    if (!(p_rcsr(0)&0x100)) return -1;
    p_wcsr(0,0x42);                                            /* STRT | IENA */
    p_rcur=p_tcur=0; return 0;
}
static int pcnet_tx(const uint8_t *f,int len){
    uint32_t *d=&p_tx[p_tcur*4];
    for (int i=0;i<100000 && (d[1]&0x80000000u);i++) udelay(1);
    if (len>1514) len=1514; memcpy(p_txb[p_tcur],f,len); if (len<60){ memset(p_txb[p_tcur]+len,0,60-len); len=60; }
    d[1]=0x80000000u|0x03000000u|(0xF000|((-len)&0xFFF)); MB();   /* OWN | STP | ENP */
    p_wcsr(0,0x48);                                            /* TDMD | IENA */
    p_tcur=(p_tcur+1)%P_N; return 0;
}
static void pcnet_rx(void (*cb)(const uint8_t*,int)){
    for (;;){
        uint32_t *d=&p_rx[p_rcur*4]; if (d[1]&0x80000000u) break;
        int len=d[2]&0xFFF;
        if (!(d[1]&0x40000000u) && len>=18 && len<=1600) cb(p_rxb[p_rcur],len-4);
        d[2]=0; MB(); d[1]=0x80000000u|(0xF000|((-2048)&0xFFF)); p_rcur=(p_rcur+1)%P_N;
    }
}
static void pcnet_ack(void){ uint32_t v=p_rcsr(0); p_wcsr(0,(v&0x7F00)|0x40); }

#endif
#if CONFIG_NIC_VIRTIO
/* ============================== virtio-net (legacy, I/O BAR) ============================== */
#define V_RXN 32
static uint16_t v_io; static uint8_t *v_q[2]; static uint16_t v_qs[2]; static uint8_t *v_rxb, *v_txb; static uint16_t v_rlast, v_tidx;
#define VQ_AVAIL(q)   ((uint8_t*)(q))
static uint32_t vq_used_off(uint16_t n){ return (n*16+6+2*n+4095)&~4095u; }
static int vq_setup(int q){
    outw(v_io+0x0E,q); uint16_t n=inw(v_io+0x0C); if (!n || n>1024) return -1;
    uint32_t sz=vq_used_off(n)+6+8*n; v_q[q]=dma_alloc(sz,4096); if(!v_q[q]) return -1; v_qs[q]=n;
    outl(v_io+0x08,(uint32_t)v_q[q]>>12); return 0;
}
static int virtio_init(struct pcidev *p, uint8_t *mac){
    if (!(p->bar[0]&1)) return -1;
    pci_enable(p,0,1); v_io=p->bar[0]&~3u;
    outb(v_io+0x12,0); outb(v_io+0x12,1); outb(v_io+0x12,3);   /* RESET, ACK, DRIVER */
    uint32_t feat=inl(v_io); outl(v_io+4,feat&(1u<<5));         /* only VIRTIO_NET_F_MAC */
    if (vq_setup(0)<0 || vq_setup(1)<0) return -1;
    for (int i=0;i<6;i++) mac[i]=inb(v_io+0x14+i);
    v_rxb=dma_alloc(V_RXN*2048,16); v_txb=dma_alloc(2048,16); if(!v_rxb||!v_txb) return -1;
    uint16_t n=v_qs[0]; uint32_t *desc=(uint32_t*)v_q[0]; uint16_t *av=(uint16_t*)(v_q[0]+n*16);
    for (int i=0;i<V_RXN;i++){ desc[i*4]=(uint32_t)v_rxb+i*2048; desc[i*4+1]=0; desc[i*4+2]=2048; desc[i*4+3]=2; /* flags=WRITE, next=0 */
        av[2+i]=i; }
    MB(); av[1]=V_RXN; v_rlast=0; v_tidx=0;
    outb(v_io+0x12,7); outw(v_io+0x10,0);                       /* DRIVER_OK, kick RX queue */
    return 0;
}
static int virtio_tx(const uint8_t *f,int len){
    if (len>1514) len=1514; memset(v_txb,0,10); memcpy(v_txb+10,f,len);
    uint16_t n=v_qs[1]; uint32_t *desc=(uint32_t*)v_q[1]; uint16_t *av=(uint16_t*)(v_q[1]+n*16);
    volatile uint16_t *used=(volatile uint16_t*)(v_q[1]+vq_used_off(n));
    desc[0]=(uint32_t)v_txb; desc[1]=0; desc[2]=len+10; desc[3]=0;
    av[2+(v_tidx%n)]=0; MB(); v_tidx++; av[1]=v_tidx; MB(); outw(v_io+0x10,1);
    for (int i=0;i<100000 && used[1]!=v_tidx;i++) udelay(1);
    return 0;
}
static void virtio_rx(void (*cb)(const uint8_t*,int)){
    uint16_t n=v_qs[0]; uint16_t *av=(uint16_t*)(v_q[0]+n*16); volatile uint8_t *u=v_q[0]+vq_used_off(n);
    int kick=0;
    while (v_rlast!=*(volatile uint16_t*)(u+2)){
        uint32_t id=*(volatile uint32_t*)(u+4+(v_rlast%n)*8), len=*(volatile uint32_t*)(u+8+(v_rlast%n)*8);
        if (id<V_RXN && len>10+14 && len<=2048) cb(v_rxb+id*2048+10,len-10);
        av[2+(av[1]%n)]=id; MB(); av[1]++; v_rlast++; kick=1;
    }
    if (kick){ MB(); outw(v_io+0x10,0); }
}
static void virtio_ack(void){ (void)inb(v_io+0x13); }

#endif
/* ============================== probing ============================== */
#if CONFIG_NIC_RTL8139
static const struct nic_drv drv_rtl8139={"rtl8139",rtl8139_init,rtl8139_tx,rtl8139_rx,rtl8139_ack};
#endif
#if CONFIG_NIC_E1000
static const struct nic_drv drv_e1000  ={"e1000",e1000_init,e1000_tx,e1000_rx,e1000_ack};
#endif
#if CONFIG_NIC_RTL8169
static const struct nic_drv drv_rtl8169={"rtl8168/8169",rtl8169_init,rtl8169_tx,rtl8169_rx,rtl8169_ack};
#endif
#if CONFIG_NIC_PCNET
static const struct nic_drv drv_pcnet  ={"pcnet32",pcnet_init,pcnet_tx,pcnet_rx,pcnet_ack};
#endif
#if CONFIG_NIC_VIRTIO
static const struct nic_drv drv_virtio ={"virtio-net",virtio_init,virtio_tx,virtio_rx,virtio_ack};

#endif

static const struct nic_drv *match(uint16_t v, uint16_t d, const char **model){
    *model="";
    if (v==0x10EC){
#if CONFIG_NIC_RTL8139
        if (d==0x8139){ *model="RTL8139"; return &drv_rtl8139; }
#endif
#if CONFIG_NIC_RTL8169
        if (d==0x8168){ *model="RTL8111/8168"; return &drv_rtl8169; } if (d==0x8169){ *model="RTL8169"; return &drv_rtl8169; }
        if (d==0x8167){ *model="RTL8110SC/8169SC"; return &drv_rtl8169; } if (d==0x8136){ *model="RTL810x"; return &drv_rtl8169; }
#endif
    }
#if CONFIG_NIC_E1000
    if (v==0x8086){
        switch (d){
        case 0x1000: case 0x1001: case 0x1004: case 0x1008: case 0x1009: case 0x100C: case 0x100D: case 0x100E: case 0x100F:
        case 0x1010: case 0x1011: case 0x1012: case 0x1013: case 0x1015: case 0x1016: case 0x1017: case 0x1018: case 0x1019: case 0x101A: case 0x101D:
        case 0x1026: case 0x1027: case 0x1028: case 0x1075: case 0x1076: case 0x1077: case 0x1078: case 0x1079: case 0x107A: case 0x107B: case 0x107C:
            *model="82540/82541/82543/82544/82545/82546/82547"; return &drv_e1000;
        case 0x1049: case 0x104A: case 0x104B: case 0x104C: case 0x104D: case 0x10A4: case 0x10A5: case 0x10B5: case 0x10B9: case 0x10BA: case 0x10BB: case 0x10BC:
        case 0x10C0: case 0x10C2: case 0x10C3: case 0x10C4: case 0x10C5: case 0x10CB: case 0x10CD: case 0x10CE: case 0x10D3: case 0x10D5: case 0x10D9: case 0x10DA:
        case 0x10DE: case 0x10DF: case 0x10E5: case 0x10EA: case 0x10EB: case 0x10EF: case 0x10F0: case 0x10F5: case 0x1501: case 0x1502: case 0x1503:
        case 0x294C: case 0x153A: case 0x153B: case 0x155A: case 0x1559: case 0x15A0: case 0x15A1: case 0x15A2: case 0x15A3: case 0x156F: case 0x1570: case 0x15B7:
        case 0x15B8: case 0x15B9: case 0x15BB: case 0x15BC: case 0x15BD: case 0x15BE: case 0x15D6: case 0x15D7: case 0x15D8: case 0x15E3:
            *model="e1000e family (82566/82567/82571/82572/82574/82577-82579/I217/I218/I219)"; return &drv_e1000;
        }
    }
#endif
#if CONFIG_NIC_PCNET
    if (v==0x1022 && d==0x2000){ *model="Am79C970A/79C973 PCnet-FAST"; return &drv_pcnet; }
#endif
#if CONFIG_NIC_VIRTIO
    if (v==0x1AF4 && (d==0x1000 || d==0x1041)){ *model="virtio network device"; return &drv_virtio; }
#endif
    return NULL;
}

static int nic_found;
int nic_present(void){ return nic_found; }
void nic_mmio_hints(void){        /* called before paging is set up: ask vmm_init to map NIC MMIO windows */
    int k=0; for (int i=0;i<16;i++) vmm_mmio_hint[i]=0;
    for (int i=0;i<pci_ndevs && k<16;i++){
        struct pcidev *p=&pci_devs[i]; const char *m;
#if CONFIG_USB_EHCI
        if ((p->cls>>8)==0x0C0320 && p->hdr==0 && (p->bar[0]&~0xFu) && !(p->bar[0]&1)){ vmm_mmio_hint[k++]=p->bar[0]&~0xFu; continue; }   /* EHCI operational registers */
#endif
        if ((p->cls>>8)==0x040300 && p->hdr==0 && (p->bar[0]&~0xFu) && !(p->bar[0]&1)){ vmm_mmio_hint[k++]=p->bar[0]&~0xFu; continue; }   /* Intel HD Audio registers */
        if ((p->cls>>24)!=2 || !match(p->vid,p->did,&m)) continue;
        for (int b=0;b<6;b++){ uint32_t v=p->bar[b]; if (!v || (v&1)) continue;
            if (((v>>1)&3)==2){ if (b<5 && p->bar[b+1]) { b++; continue; } b++; }
            if (k<16) vmm_mmio_hint[k++]=v&~0xFu; }
    }
}
int nic_probe(uint8_t mac[6], int *irq, const char **name){
    for (int i=0;i<pci_ndevs;i++){
        struct pcidev *p=&pci_devs[i]; const char *model; const struct nic_drv *d;
        if (p->hdr!=0 || (p->cls>>24)!=2) continue;
        if (!(d=match(p->vid,p->did,&model))) continue;
        klogf("[net] %02x:%02x.%d %04x:%04x %s - driver %s\n",p->bus,p->dev,p->fn,p->vid,p->did,model,d->name);
        if (d->init(p,mac)==0){ drv=d; dev=p; *irq=(p->irq<16)?p->irq:-1; *name=d->name; nic_found=1; return 0; }
        klogf("[net] driver %s failed to initialise this device, trying next\n",d->name);
    }
    for (int i=0;i<pci_ndevs;i++){ struct pcidev *p=&pci_devs[i];
        if ((p->cls>>24)==2) klogf("[net] unsupported network controller %04x:%04x at %02x:%02x.%d\n",p->vid,p->did,p->bus,p->dev,p->fn); }
    return -1;
}
int nic_tx(const uint8_t *f,int len){ return drv?drv->tx(f,len):-1; }
void nic_rx_poll(void (*cb)(const uint8_t*,int)){ if (drv) drv->rx(cb); }
void nic_irq_ack(void){ if (drv) drv->ack(); }
