/* Intel High Definition Audio (HDA) driver with an OSS-style /dev/dsp (the sound API of the BSDs and old Linux).
 * Polling only (no interrupts).  Output only: one DMA stream, 48 kHz / 16 bit / stereo on the wire; the write path
 * converts mono, 8 bit and other sample rates (nearest neighbour).  Tested in QEMU (intel-hda + hda-duplex). */
#include "kernel.h"

#define GCAP      0x00
#define GCTL      0x08
#define STATESTS  0x0E
#define INTCTL    0x20
#define CORBLBASE 0x40
#define CORBUBASE 0x44
#define CORBWP    0x48
#define CORBRP    0x4A
#define CORBCTL   0x4C
#define CORBSIZE  0x4E
#define RIRBLBASE 0x50
#define RIRBUBASE 0x54
#define RIRBWP    0x58
#define RINTCNT   0x5A
#define RIRBCTL   0x5C
#define RIRBSIZE  0x5E

static volatile uint8_t *hb;
#define R8(o)  (*(volatile uint8_t  *)(hb+(o)))
#define R16(o) (*(volatile uint16_t *)(hb+(o)))
#define R32(o) (*(volatile uint32_t *)(hb+(o)))
static inline void barrier(void){ asm volatile("":::"memory"); }
static int snd_chan;
static void msleep(int ms){ int t=(ms+9)/10; if (t<1) t=1; current->wake_tick=ticks+t; sleep_on(&snd_chan); current->wake_tick=0; }
static void udelay(int us){ while (us-- > 0) asm volatile("outb %%al,$0x80"::"a"(0)); }

static int wait16(uint32_t off, uint16_t mask, uint16_t want, int us){
    for (int i=0;i<us/2;i++){ if ((R16(off)&mask)==want) return 0; udelay(2); } return -1;
}

/* ---------------- CORB / RIRB command interface ---------------- */
static uint32_t *corb, *rirb;
static uint16_t rirb_rp;
static int cad;                                /* codec address in use */

static int hda_cmd(uint32_t verb, uint32_t *resp){
    uint16_t wp=(R16(CORBWP)+1)&0xFF; corb[wp]=verb; barrier(); R16(CORBWP)=wp;
    for (int i=0;i<20000;i++){
        while ((R16(RIRBWP)&0xFF)!=rirb_rp){
            rirb_rp=(rirb_rp+1)&0xFF;
            if (rirb[rirb_rp*2+1]&0x10) continue;          /* unsolicited response: not ours */
            if (resp) *resp=rirb[rirb_rp*2];
            R8(0x5D)=0x05;                                    /* ack RINTFL/overrun: the controller pauses the CORB until we do */
            return 0;
        }
        udelay(5);
    }
    return -1;
}
static uint32_t gp(int nid,int param){ uint32_t r=0; hda_cmd(((uint32_t)cad<<28)|((uint32_t)nid<<20)|(0xF00u<<8)|(uint32_t)param,&r); return r; }
static uint32_t vb(int nid,uint32_t verb12,uint32_t payload8){ uint32_t r=0; hda_cmd(((uint32_t)cad<<28)|((uint32_t)nid<<20)|(verb12<<8)|(payload8&0xFF),&r); return r; }
static void vb16(int nid,uint32_t verb4,uint32_t payload16){ hda_cmd(((uint32_t)cad<<28)|((uint32_t)nid<<20)|(verb4<<16)|(payload16&0xFFFF),NULL); }

/* ---------------- codec topology ---------------- */
struct wid { uint8_t type, nconn; uint32_t cap; uint8_t conn[32]; };
static struct wid W[256];
static int afg, wstart, wend;
static uint32_t afg_oac, afg_iac;

static void read_conn(int nid){
    struct wid *w=&W[nid]; uint32_t len=gp(nid,0x0E); int n=len&0x7F, lf=(len&0x80)!=0, per=lf?2:4; w->nconn=0;
    for (int i=0;i<n;i+=per){
        uint32_t r=vb(nid,0xF02,(uint32_t)i);
        for (int k=0;k<per && i+k<n && w->nconn<32;k++){
            uint32_t e=lf ? (r>>(16*k))&0x7FFF : (r>>(8*k))&0x7F;
            w->conn[w->nconn++]=(uint8_t)e;
        }
    }
}
static int dfs(int nid,int depth,int *pn,int *pi,int *pl){
    if (depth>5) return -1;
    struct wid *w=&W[nid];
    for (int i=0;i<w->nconn;i++){
        int c=w->conn[i]; if (c<wstart || c>=wend) continue;
        int t=W[c].type, d=-1;
        if (t==0) d=c; else if (t==2 || t==3) d=dfs(c,depth+1,pn,pi,pl);
        if (d>=0){ if (*pl<8){ pn[*pl]=nid; pi[*pl]=i; (*pl)++; } return d; }
    }
    return -1;
}
static void unmute(int nid,int idx_in){
    uint32_t cap=W[nid].cap;
    if (cap&4){ uint32_t ac=(cap&8)?gp(nid,0x12):afg_oac; vb16(nid,0x3,0xB000|(ac&0x7F)); }              /* output amp, both channels, 0 dB, unmuted */
    if ((cap&2) && idx_in>=0){ uint32_t ic=(cap&8)?gp(nid,0x0D):afg_iac; vb16(nid,0x3,0x7000|((uint32_t)idx_in<<8)|(ic&0x7F)); }
}

static int dacs[8], ndac;
static const char *devname(int t){ static const char *n[]={"line out","speaker","headphone","cd","spdif out","digital out","modem line","modem handset"}; return t<8?n[t]:"other"; }

static int codec_setup(void){
    uint32_t sub=gp(0,0x04); int fgs=(sub>>16)&0xFF, nfg=sub&0xFF; afg=-1;
    for (int i=0;i<nfg;i++) if ((gp(fgs+i,0x05)&0xFF)==1){ afg=fgs+i; break; }
    if (afg<0) return -1;
    vb(afg,0x705,0); udelay(20000);                                   /* AFG to D0 */
    sub=gp(afg,0x04); wstart=(sub>>16)&0xFF; wend=wstart+(int)(sub&0xFF); if (wend>256) wend=256;
    afg_oac=gp(afg,0x12); afg_iac=gp(afg,0x0D);
    for (int n=wstart;n<wend;n++){ W[n].cap=gp(n,0x09); W[n].type=(W[n].cap>>20)&0xF; if (W[n].cap&(1u<<8)) read_conn(n); else W[n].nconn=0; }
    { uint32_t vid=gp(0,0); klogf("[audio]   codec %d: vendor %08x%s, AFG nid %d, widgets %d..%d\n",cad,vid,(vid>>16)==0x10ec?" (Realtek)":(vid>>16)==0x1af4?" (QEMU)":(vid>>16)==0x14f1?" (Conexant)":(vid>>16)==0x11d4?" (Analog Devices)":(vid>>16)==0x111d?" (IDT/Tempo)":(vid>>16)==0x8086?" (Intel)":"",afg,wstart,wend-1); }
    for (int n=wstart;n<wend;n++){
        char b[200]; ksnprintf(b,sizeof b,"[audio]   nid %d type %d cap %08x conn:",n,W[n].type,W[n].cap);
        for (int k=0;k<W[n].nconn;k++){ int l=strlen(b); ksnprintf(b+l,sizeof b-l," %d",W[n].conn[k]); }
        if (W[n].type==4){ int l=strlen(b); ksnprintf(b+l,sizeof b-l," cfg %08x pincap %08x",vb(n,0xF1C,0),gp(n,0x0C)); }
        klogf("%s\n",b);
    }
    int npins=0; ndac=0;
    for (int n=wstart;n<wend;n++){
        if (W[n].type!=4) continue;
        uint32_t cfg=vb(n,0xF1C,0), pc=gp(n,0x0C);
        int conn=(cfg>>30)&3, dt=(cfg>>20)&0xF;
        if (conn==1 || dt>2 || !(pc&(1u<<4))) continue;                 /* no jack / not an analog output / cannot output */
        int pn[8], pi[8], pl=0, d=dfs(n,0,pn,pi,&pl);
        if (d<0) continue;
        for (int k=0;k<pl;k++){
            int nid=pn[k]; vb(nid,0x705,0);
            if (W[nid].nconn>1) vb(nid,0x701,(uint32_t)pi[k]);
            unmute(nid,pi[k]);
        }
        vb(d,0x705,0); unmute(d,-1);
        vb(n,0x705,0); unmute(n,-1);
        vb(n,0x707,dt==2?0xC0:0x40);                                      /* pin: output enable (+ headphone amp) */
        if (pc&(1u<<16)) vb(n,0x70C,2);                                   /* EAPD on */
        int have=0; for (int k=0;k<ndac;k++) if (dacs[k]==d) have=1;
        if (!have && ndac<8) dacs[ndac++]=d;
        klogf("[audio]   pin nid %d (%s) -> DAC nid %d\n",n,devname(dt),d);
        npins++;
    }
    return npins ? 0 : -1;
}

/* ---------------- shared output ring ---------------- */
#define RING 65536u
static uint32_t sbase;                            /* output stream descriptor register offset */
static uint8_t *ring; static uint32_t *bdl;
static int snd_ok, running;
static uint32_t played, cleared, last_l;
static void snd_alloc_ring(void){ if (!ring){ ring=(uint8_t*)pmm_alloc_range(RING/4096); memset(ring,0,RING); } }
/* backend hooks: the HDA and AC'97 drivers only program the DMA engine; everything else is shared */
static void (*be_start)(void), (*be_stop)(void);
static uint32_t (*be_pos)(void);                                   /* current DMA position inside the ring, in bytes */

static void hda_stream_start(void){
    R8(sbase)=1; for (int i=0;i<1000 && !(R8(sbase)&1);i++) udelay(10);
    R8(sbase)=0; for (int i=0;i<1000 &&  (R8(sbase)&1);i++) udelay(10);
    R8(sbase+2)=(uint8_t)(1<<4);                                  /* stream tag 1 */
    R16(sbase+0x12)=0x0011;                                       /* 48 kHz, 16 bit, 2 channels */
    R32(sbase+0x08)=RING; R16(sbase+0x0C)=3;                      /* cyclic buffer length, last valid BDL index */
    R32(sbase+0x18)=(uint32_t)bdl; R32(sbase+0x1C)=0;
    R8(sbase)=2;                                                   /* RUN */
}
static void hda_stream_stop(void){ R8(sbase)&=(uint8_t)~2; }
static uint32_t hda_pos(void){ return R32(sbase+4)&(RING-1); }

static void stream_stop(void){ if (snd_ok && be_stop) be_stop(); running=0; }
static void stream_start(void){
    if (running) return;
    memset(ring,0,RING);
    played=0; cleared=0; last_l=0;
    be_start(); running=1;
}
static void sync_played(void){ uint32_t l=be_pos()&(RING-1); played+=(l-last_l)&(RING-1); last_l=l;
    while (cleared!=played){ ring[cleared&(RING-1)]=0; cleared++; } }          /* silence everything already played */

/* ---------------- software mixer ----------------
   Every open of /dev/dsp (or /dev/audio) is its own stream with its own format and write cursor. Streams are converted to
   48 kHz S16 stereo and ADDED (saturating) into the shared DMA ring ahead of the play position; the ring behind the play
   position is cleared, so silence is the identity of the sum. Master volume (0..100) is applied while mixing.            */
struct dstream { uint32_t rate, ch, fmt, acc, wpos; int active; };
static int nstreams; static int master_vol=100, pcm_vol=100;
static struct dstream *dst(struct file *f){
    struct dstream *d=f->priv;
    if (!d){ d=kzalloc(sizeof *d); if (!d) return NULL; d->rate=48000; d->ch=2; d->fmt=0x10; f->priv=d; }
    return d;
}
static inline int sat16(int v){ return v>32767?32767:v<-32768?-32768:v; }

static int dsp_write(struct file *f, const void *buf, size_t n){
    if (!snd_ok) return -ENODEV;
    if (!uptr_ok(buf,(uint32_t)n)) return -EFAULT;
    struct dstream *d=dst(f); if (!d) return -ENOMEM;
    if (!d->active){ d->active=1; nstreams++; stream_start(); sync_played(); d->wpos=played+2048; d->acc=0; }
    uint32_t bps=(d->fmt==0x08?1:2)*d->ch;                        /* bytes per input frame */
    const uint8_t *s=buf; size_t done=0;
    while (done+bps<=n){
        uint32_t frames=(uint32_t)((n-done)/bps); if (frames>256) frames=256;
        uint32_t maxout=(frames*48000u/d->rate+2)*4;
        for (int tries=0;;tries++){
            sync_played();
            if ((int32_t)(d->wpos-played)<512) d->wpos=played+2048;     /* underrun: resynchronise this stream */
            if (RING-(d->wpos-played) > maxout+1024) break;
            if (tries>2000) return done?(int)done:-EIO;
            msleep(2);
        }
        int gain=master_vol*pcm_vol*256/10000;                   /* 0..256 */
        for (uint32_t i=0;i<frames;i++,s+=bps){
            int l,r;
            if (d->fmt==0x08){ l=((int)s[0]-128)<<8; r=d->ch==2?((int)s[1]-128)<<8:l; }
            else { l=(int16_t)(s[0]|(s[1]<<8)); r=d->ch==2?(int16_t)(s[2]|(s[3]<<8)):l; }
            l=l*gain>>8; r=r*gain>>8;
            d->acc+=48000;
            while (d->acc>=d->rate){
                d->acc-=d->rate;
                uint32_t o=d->wpos&(RING-1);
                int ml=sat16((int16_t)(ring[o]|(ring[o+1]<<8))+l), mr=sat16((int16_t)(ring[o+2]|(ring[o+3]<<8))+r);
                ring[o]=(uint8_t)ml; ring[o+1]=(uint8_t)(ml>>8); ring[o+2]=(uint8_t)mr; ring[o+3]=(uint8_t)(mr>>8);
                d->wpos+=4;
            }
        }
        done+=(size_t)frames*bps;
    }
    return (int)n;
}
static void dsp_close(struct file *f){
    struct dstream *d=f->priv; if (!d) return;
    if (d->active && snd_ok){
        for (int i=0;i<600;i++){ sync_played(); if ((int32_t)(d->wpos-played)<=0) break; msleep(5); }     /* drain this stream */
        d->active=0; if (--nstreams==0) stream_stop();
    }
    kfree(d); f->priv=NULL;
}
static int dsp_read(struct file *f, void *b, size_t n){ (void)f;(void)b;(void)n; return 0; }
static int dsp_ioctl(struct file *f, uint32_t c, uint32_t a){
    int *p=(int*)a; struct dstream *d=dst(f); if (!d) return -ENOMEM;
    switch (c){
    case 0x5000: case 0x5001: case 0x5008: return 0;                                    /* RESET / SYNC / POST */
    case 0xC0045002: if(!uptr_ok(p,4)) return -EFAULT; if (*p<4000) *p=4000; if (*p>96000) *p=96000; d->rate=(uint32_t)*p; return 0;       /* SPEED */
    case 0xC0045003: if(!uptr_ok(p,4)) return -EFAULT; d->ch=*p?2:1; return 0;                                                         /* STEREO */
    case 0xC0045006: if(!uptr_ok(p,4)) return -EFAULT; d->ch=*p>=2?2:1; *p=(int)d->ch; return 0;                                       /* CHANNELS */
    case 0xC0045005: if(!uptr_ok(p,4)) return -EFAULT; d->fmt=(*p==0x08)?0x08:0x10; *p=(int)d->fmt; return 0;                          /* SETFMT: U8 / S16LE */
    case 0x8004500B: if(!uptr_ok(p,4)) return -EFAULT; *p=0x18; return 0;                                                              /* GETFMTS */
    case 0xC004500A: return 0;                                                                                                         /* SETFRAGMENT */
    case 0xC0045004: if(!uptr_ok(p,4)) return -EFAULT; *p=4096; return 0;                                                              /* GETBLKSIZE */
    case 0x8004500F: if(!uptr_ok(p,4)) return -EFAULT; *p=0; return 0;                                                                 /* GETCAPS */
    }
    return -ENOTTY;
}
static const struct fops dsp_ops={dsp_read,dsp_write,dsp_ioctl,NULL,dsp_close};

/* /dev/mixer: OSS mixer subset (master "volume" and "pcm", both 0..100 per channel, stereo-identical) */
static int mixer_ioctl(struct file *f, uint32_t c, uint32_t a){
    (void)f; int *p=(int*)a;
    switch (c){
    case 0x80044DFE: case 0x80044DFD: case 0x80044DFB: if(!uptr_ok(p,4)) return -EFAULT; *p=(c==0x80044DFE)?((1<<0)|(1<<4)):(c==0x80044DFD?0:((1<<0)|(1<<4))); return 0;   /* DEVMASK / RECMASK / STEREODEVS */
    case 0x80044DFC: if(!uptr_ok(p,4)) return -EFAULT; *p=0; return 0;                                                                                               /* CAPS */
    case 0x80044D00: if(!uptr_ok(p,4)) return -EFAULT; *p=master_vol|(master_vol<<8); return 0;                                                                     /* READ_VOLUME */
    case 0x80044D04: if(!uptr_ok(p,4)) return -EFAULT; *p=pcm_vol|(pcm_vol<<8); return 0;                                                                           /* READ_PCM */
    case 0xC0044D00: case 0xC0044D04: { if(!uptr_ok(p,4)) return -EFAULT; int l=*p&0xFF, r=(*p>>8)&0xFF; if (l>100) l=100; if (r>100) r=100;
        int v=(l+r)/2; if (c==0xC0044D00) master_vol=v; else pcm_vol=v; *p=v|(v<<8); return 0; }                                                                  /* WRITE_VOLUME / WRITE_PCM */
    }
    return -ENOTTY;
}
static const struct fops mixer_ops={dsp_read,NULL,mixer_ioctl,NULL,NULL};

/* ---------------- controller bring-up ---------------- */
static int hda_init(struct pcidev *p){
    uint32_t bar=p->bar[0]; if ((bar&1) || !(bar&~0xFu)) return -1;
    uint32_t c=pci_read(p->bus,p->dev,p->fn,4); pci_write(p->bus,p->dev,p->fn,4,(c|6)&~0x400u);   /* memory space + bus master */
    if (p->vid==0x8086) pci_write(p->bus,p->dev,p->fn,0x44,pci_read(p->bus,p->dev,p->fn,0x44)&~7u);   /* Intel: traffic class 0 */
    hb=(volatile uint8_t*)ioremap(bar&~0xFu);
    uint16_t gcap=R16(GCAP); int iss=(gcap>>8)&0xF, oss=(gcap>>12)&0xF;
    klogf("[audio] HDA %04x:%04x at %02x:%02x.%d mmio %08x: version %d.%d, %d output / %d input streams, 64-bit %s\n",p->vid,p->did,p->bus,p->dev,p->fn,bar&~0xFu,
          R8(3),R8(2),oss,iss,(gcap&1)?"yes":"no");
    if (!oss) return -1;
    R32(GCTL)&=~1u; for (int i=0;i<2000 && (R32(GCTL)&1);i++) udelay(10);
    udelay(200); R32(GCTL)|=1u; for (int i=0;i<2000 && !(R32(GCTL)&1);i++) udelay(10);
    if (!(R32(GCTL)&1)){ klogf("[audio]   controller reset failed\n"); return -1; }
    for (int i=0;i<200 && !(R16(STATESTS)&0x7FFF);i++) udelay(1000);
    uint16_t st=R16(STATESTS)&0x7FFF; if (!st){ klogf("[audio]   no codec present\n"); return -1; }
    R32(INTCTL)=0;
    uint32_t pg=pmm_alloc_range(1); corb=(uint32_t*)pg; memset(corb,0,4096);
    pg=pmm_alloc_range(1); rirb=(uint32_t*)pg; memset(rirb,0,4096);
    R8(CORBCTL)=0; R8(RIRBCTL)=0; udelay(100);
    R8(CORBSIZE)=2; R8(RIRBSIZE)=2;                                   /* 256 entries each */
    R32(CORBLBASE)=(uint32_t)corb; R32(CORBUBASE)=0; R32(RIRBLBASE)=(uint32_t)rirb; R32(RIRBUBASE)=0;
    R16(CORBRP)=0x8000; wait16(CORBRP,0x8000,0x8000,1000); R16(CORBRP)=0; wait16(CORBRP,0x8000,0,1000);
    R16(CORBWP)=0; R16(RIRBWP)=0x8000; R16(RINTCNT)=1; rirb_rp=0;
    R8(CORBCTL)=2; R8(RIRBCTL)=3; udelay(100);                         /* RIRB: DMA on + response-interrupt flag (global interrupts stay off) */
    int found=0;
    for (cad=0;cad<15;cad++){ if (!(st&(1u<<cad))) continue; if (codec_setup()==0){ found=1; break; } }
    if (!found){ klogf("[audio]   no usable analog output found\n"); return -1; }
    snd_alloc_ring();
    bdl=(uint32_t*)pmm_alloc_range(1); memset(bdl,0,4096);
    for (int i=0;i<4;i++){ bdl[i*4]=(uint32_t)ring+(uint32_t)i*(RING/4); bdl[i*4+1]=0; bdl[i*4+2]=RING/4; bdl[i*4+3]=0; }
    sbase=0x80+(uint32_t)iss*0x20;
    for (int i=0;i<ndac;i++){ vb16(dacs[i],0x2,0x0011); vb(dacs[i],0x706,0x10); }        /* converter format + stream 1, channel 0 */
    be_start=hda_stream_start; be_stop=hda_stream_stop; be_pos=hda_pos;
    snd_ok=1;
    return 0;
}

/* ---------------- AC'97 (Intel ICH family and compatibles; codecs such as Realtek ALC650 use the standard registers) ---------------- */
static uint16_t nam, nabm;
static uint32_t *ac_bdl;
#define PO 0x10                                                   /* PCM-out bus master register block inside NABM */
static void ac_start(void){
    outb(nabm+PO+0x0B,0x02); for (int i=0;i<1000 && (inb(nabm+PO+0x0B)&2);i++) udelay(10);     /* reset the PCM-out engine */
    outl(nabm+PO+0x00,(uint32_t)ac_bdl);
    outb(nabm+PO+0x05,31);                                        /* LVI: all 32 descriptors valid */
    outw(nabm+PO+0x06,0x1C);                                      /* clear status */
    outb(nabm+PO+0x0B,0x01);                                      /* run */
}
static void ac_stop(void){ outb(nabm+PO+0x0B,0x00); }
static uint32_t ac_pos(void){
    uint8_t civ=inb(nabm+PO+0x04);
    outb(nabm+PO+0x05,(uint8_t)((civ-1)&31));                     /* keep the ring running: everything except the buffer just played stays valid */
    uint32_t picb=inw(nabm+PO+0x08); if (picb>2048) picb=2048;
    return ((uint32_t)(civ&15)*4096u + (4096u-picb*2u)) & (RING-1);
}
static int ac97_init(struct pcidev *p){
    if (!(p->bar[0]&1) || !(p->bar[1]&1)) return -1;
    nam=(uint16_t)(p->bar[0]&~3u); nabm=(uint16_t)(p->bar[1]&~3u);
    uint32_t c=pci_read(p->bus,p->dev,p->fn,4); pci_write(p->bus,p->dev,p->fn,4,c|5);          /* I/O space + bus master */
    outl(nabm+0x2C,0x02);                                         /* GLOB_CNT: release AC-link cold reset */
    int ready=0; for (int i=0;i<1000;i++){ if (inl(nabm+0x30)&0x100){ ready=1; break; } udelay(1000); }
    if (!ready){ klogf("[audio] AC'97 %04x:%04x: primary codec not ready\n",p->vid,p->did); return -1; }
    outw(nam+0x00,0); for (int i=0;i<500;i++){ if ((inw(nam+0x26)&0xF)==0xF) break; udelay(1000); }       /* codec reset, wait for ADC/DAC/ANL/REF */
    uint16_t id1=inw(nam+0x7C), id2=inw(nam+0x7E);
    char v[5]={(char)(id1>>8),(char)id1,(char)(id2>>8),0,0}; for (int i=0;i<3;i++) if (v[i]<32||v[i]>126) v[i]='?';
    klogf("[audio] AC'97 %04x:%04x at %02x:%02x.%d NAM %04x NABM %04x: codec %04x%04x (%s%s)\n",p->vid,p->did,p->bus,p->dev,p->fn,nam,nabm,id1,id2,v,
          (id1==0x414C && (id2>>8)==0x43)?", Realtek ALC":"");
    outw(nam+0x02,0x0000); outw(nam+0x04,0x0000); outw(nam+0x06,0x0000); outw(nam+0x18,0x0808);   /* master, headphone, mono unmuted at 0 dB; PCM out */
    snd_alloc_ring();
    ac_bdl=(uint32_t*)pmm_alloc_range(1); memset(ac_bdl,0,4096);
    for (int i=0;i<32;i++){ ac_bdl[i*2]=(uint32_t)ring+(uint32_t)(i&15)*4096u; ac_bdl[i*2+1]=2048; }  /* 32 entries of 2048 samples over a 64 KB ring */
    be_start=ac_start; be_stop=ac_stop; be_pos=ac_pos; snd_ok=1;
    return 0;
}

void audio_init(void){
    for (int pass=0;pass<2 && !snd_ok;pass++){
        for (int i=0;i<pci_ndevs && !snd_ok;i++){
            struct pcidev *p=&pci_devs[i];
            if (p->hdr!=0) continue;
            if (pass==0 && (p->cls>>8)==0x040300) hda_init(p);
            if (pass==1 && (p->cls>>8)==0x040100) ac97_init(p);
        }
    }
    if (snd_ok){
        vfs_mkdev("/dev/dsp",&dsp_ops,NULL); vfs_mkdev("/dev/audio",&dsp_ops,NULL); vfs_mkdev("/dev/mixer",&mixer_ops,NULL);
        klogf("[audio] /dev/dsp ready: software mixer for any number of simultaneous streams (S16LE/U8, mono/stereo, any rate), /dev/mixer volume\n");
    } else klogf("[audio] no supported audio controller\n");
}
