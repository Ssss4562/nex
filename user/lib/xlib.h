/* tiny X11 client library (raw wire protocol, no Xlib) */
#pragma once
#include "nx.h"

#define KeyPressMask 1
#define KeyReleaseMask 2
#define ButtonPressMask 4
#define ButtonReleaseMask 8
#define PointerMotionMask 64
#define ExposureMask (1<<15)
#define StructureNotifyMask (1<<17)

static struct { int fd; uint32_t base, next, root; uint8_t out[16384]; int olen; uint32_t keymap[256][2]; } X;

static inline void xp16(uint8_t *b,int o,int v){ b[o]=v&255; b[o+1]=(v>>8)&255; }
static inline void xp32(uint8_t *b,int o,uint32_t v){ b[o]=v&255; b[o+1]=(v>>8)&255; b[o+2]=(v>>16)&255; b[o+3]=v>>24; }
static inline uint32_t xg32(const uint8_t *b,int o){ return b[o]|(b[o+1]<<8)|(b[o+2]<<16)|((uint32_t)b[o+3]<<24); }
static inline int xg16(const uint8_t *b,int o){ return b[o]|(b[o+1]<<8); }

static void xflush(void){
    int o=0; while (o<X.olen){ int n=write(X.fd,X.out+o,X.olen-o); if (n<=0) break; o+=n; }
    X.olen=0;
}
static uint8_t *xalloc(int op,int data,int bytes){
    int words=(bytes+3)/4;
    if (X.olen+words*4>(int)sizeof X.out) xflush();
    uint8_t *p=X.out+X.olen; X.olen+=words*4;
    memset(p,0,words*4); p[0]=op; p[1]=data; xp16(p,2,words); return p;
}
static int xread_exact(uint8_t *b,int n){
    int o=0; while (o<n){ int r=read(X.fd,b+o,n-o); if (r<=0) return -1; o+=r; } return 0;
}
static uint32_t xid(void){ return X.base|(X.next++); }

static int xopen(void){
    X.fd=usocket();
    if (uconnect(X.fd,"/tmp/.X11-unix/X0")<0) return -1;
    uint8_t s[12]={0}; s[0]='l'; xp16(s,2,11); write(X.fd,s,12);
    uint8_t h[8]; if (xread_exact(h,8)<0 || h[0]!=1) return -1;
    int n=xg16(h,6)*4; uint8_t *a=malloc(n); if (xread_exact(a,n)<0) return -1;
    X.base=xg32(a,4); X.next=1;
    int vp=(xg16(a,16)+3)&~3; int nf=a[21];
    X.root=xg32(a+32+vp+nf*8,0);
    free(a);
    uint8_t *p=xalloc(101,0,8); p[4]=8; p[5]=248; xflush();   /* GetKeyboardMapping */
    uint8_t r[32]; if (xread_exact(r,32)<0) return -1;
    int per=r[1], len=xg32(r,4)*4; uint8_t *m=malloc(len+1); xread_exact(m,len);
    for (int i=0;i<248;i++){ X.keymap[i+8][0]=xg32(m,i*per*4); X.keymap[i+8][1]=per>1?xg32(m,i*per*4+4):0; }
    free(m);
    return X.fd;
}
static uint32_t xcreate_window(uint32_t parent,int x,int y,int w,int h,uint32_t bg,uint32_t evmask){
    uint32_t id=xid(); uint8_t *p=xalloc(1,0,40);
    xp32(p,4,id); xp32(p,8,parent); xp16(p,12,x); xp16(p,14,y); xp16(p,16,w); xp16(p,18,h); xp16(p,22,1);
    xp32(p,28,(1<<1)|(1<<11)); xp32(p,32,bg); xp32(p,36,evmask); return id;
}
static void xmap(uint32_t w){ uint8_t *p=xalloc(8,0,8); xp32(p,4,w); }
static void xdestroy(uint32_t w){ uint8_t *p=xalloc(4,0,8); xp32(p,4,w); }
static void xset_title(uint32_t w,const char *t){
    int n=strlen(t); uint8_t *p=xalloc(18,0,24+n); xp32(p,4,w); xp32(p,8,39); xp32(p,12,31); p[16]=8; xp32(p,20,n); memcpy(p+24,t,n);
}
static void xset_delete_protocol(uint32_t w){
    uint8_t *p=xalloc(18,0,28); xp32(p,4,w); xp32(p,8,69); xp32(p,12,4); p[16]=32; xp32(p,20,1); xp32(p,24,70);
}
static uint32_t xcreate_gc(uint32_t d,uint32_t fg,uint32_t bg){
    uint32_t id=xid(); uint8_t *p=xalloc(55,0,24); xp32(p,4,id); xp32(p,8,d); xp32(p,12,(1<<2)|(1<<3)); xp32(p,16,fg); xp32(p,20,bg); return id;
}
static void xset_colors(uint32_t gc,uint32_t fg,uint32_t bg){
    uint8_t *p=xalloc(56,0,20); xp32(p,4,gc); xp32(p,8,(1<<2)|(1<<3)); xp32(p,12,fg); xp32(p,16,bg);
}
static void xset_font(uint32_t gc,const char *name){
    uint32_t f=xid(); int n=strlen(name); uint8_t *p=xalloc(45,0,12+n); xp32(p,4,f); xp16(p,8,n); memcpy(p+12,name,n);
    p=xalloc(56,0,16); xp32(p,4,gc); xp32(p,8,1u<<14); xp32(p,12,f);
}
static void xset_linewidth(uint32_t gc,int w){ uint8_t *p=xalloc(56,0,16); xp32(p,4,gc); xp32(p,8,1<<4); xp32(p,12,w); }
static void xfill_rect(uint32_t d,uint32_t gc,int x,int y,int w,int h){
    uint8_t *p=xalloc(70,0,20); xp32(p,4,d); xp32(p,8,gc); xp16(p,12,x); xp16(p,14,y); xp16(p,16,w); xp16(p,18,h);
}
static void xdraw_rect(uint32_t d,uint32_t gc,int x,int y,int w,int h){
    uint8_t *p=xalloc(67,0,20); xp32(p,4,d); xp32(p,8,gc); xp16(p,12,x); xp16(p,14,y); xp16(p,16,w); xp16(p,18,h);
}
static void xline(uint32_t d,uint32_t gc,int x1,int y1,int x2,int y2){
    uint8_t *p=xalloc(66,0,20); xp32(p,4,d); xp32(p,8,gc); xp16(p,12,x1); xp16(p,14,y1); xp16(p,16,x2); xp16(p,18,y2);
}
static void xarc(uint32_t d,uint32_t gc,int x,int y,int w,int h,int fill){
    uint8_t *p=xalloc(fill?71:68,0,24); xp32(p,4,d); xp32(p,8,gc); xp16(p,12,x); xp16(p,14,y); xp16(p,16,w); xp16(p,18,h); xp16(p,22,360*64);
}
static void xtext(uint32_t d,uint32_t gc,int x,int y_baseline,const char *s,int n){
    if (n>255) n=255; uint8_t *p=xalloc(76,n,16+n); xp32(p,4,d); xp32(p,8,gc); xp16(p,12,x); xp16(p,14,y_baseline); memcpy(p+16,s,n);
}
static void xclear(uint32_t w){ uint8_t *p=xalloc(61,0,16); xp32(p,4,w); }

/* returns 1 = event in ev[32], 0 = timeout, -1 = connection closed */
static int xnext_event(uint8_t *ev,int timeout_ms){
    xflush();
    for (;;){
        struct pollfd pf={X.fd,POLLIN,0};
        int r=poll(&pf,1,timeout_ms); if (r<0) return -1; if (r==0) return 0;
        if (xread_exact(ev,32)<0) return -1;
        if (ev[0]==1){ int extra=xg32(ev,4)*4; uint8_t *t=malloc(extra+1); if(extra) xread_exact(t,extra); free(t); continue; }
        if (ev[0]==0){ fprintf(2,"X error code %d opcode %d minor %d badval %x seq %d\n",ev[1],ev[10],ev[8]|(ev[9]<<8),xg32(ev,4),ev[2]|(ev[3]<<8)); continue; }
        return 1;
    }
}
/* keycode+state -> keysym */
static uint32_t xkeysym(int keycode,int state){
    uint32_t ks=X.keymap[keycode&255][(state&1)?1:0];
    if (!ks) ks=X.keymap[keycode&255][0];
    if ((state&2) && ks>='a'&&ks<='z' && !(state&1)) ks-=32;
    else if ((state&2) && ks>='A'&&ks<='Z' && (state&1)) ks+=32;
    return ks;
}
