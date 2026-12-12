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
#define SubstructureNotifyMask (1<<19)

static struct { int fd; uint32_t base, next, root, cmap, white, black; int w, h, depth;
                uint8_t out[16384]; int olen; uint32_t keymap[256][2]; } X;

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
    int sb=32+vp+nf*8;
    X.root=xg32(a+sb,0); X.cmap=xg32(a+sb+4,0); X.white=xg32(a+sb+8,0); X.black=xg32(a+sb+12,0);
    X.w=xg16(a,sb+20); X.h=xg16(a,sb+22); X.depth=a[sb+38];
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
/* override-redirect: no frame, no focus, drawn and stacked by the client */
static uint32_t xcreate_popup(uint32_t parent,int x,int y,int w,int h,uint32_t bg,uint32_t evmask){
    uint32_t id=xid(); uint8_t *p=xalloc(1,0,44);
    xp32(p,4,id); xp32(p,8,parent); xp16(p,12,x); xp16(p,14,y); xp16(p,16,w); xp16(p,18,h); xp16(p,22,1);
    xp32(p,28,(1<<1)|(1u<<9)|(1<<11)); xp32(p,32,bg); xp32(p,36,1); xp32(p,40,evmask); return id;
}
/* an input-only child: it takes the pointer clicks over the desktop without
   painting anything, and it never competes with a real window for the screen */
static uint32_t xcreate_input(uint32_t parent,int x,int y,int w,int h,uint32_t evmask){
    uint32_t id=xid(); uint8_t *p=xalloc(1,0,40);
    xp32(p,4,id); xp32(p,8,parent); xp16(p,12,x); xp16(p,14,y); xp16(p,16,w); xp16(p,18,h);
    xp16(p,22,2);                        /* InputOnly */
    xp32(p,28,(1u<<9)|(1<<11)); xp32(p,32,1); xp32(p,36,evmask);
    return id;
}
/* WarpPointer: move the pointer without generating motion events the way a
   drag would; the hotspot lands exactly on (x,y) of dst */
static void xwarp_pointer(uint32_t dst,int x,int y){
    uint8_t *p=xalloc(41,0,24);
    xp32(p,4,0); xp32(p,8,dst);
    xp16(p,12,0); xp16(p,14,0); xp16(p,16,0); xp16(p,18,0);
    xp16(p,20,x); xp16(p,22,y);
}
static void xunmap(uint32_t w){ uint8_t *p=xalloc(10,0,8); xp32(p,4,w); }
static void xmap(uint32_t w){ uint8_t *p=xalloc(8,0,8); xp32(p,4,w); }
static void xdestroy(uint32_t w){ uint8_t *p=xalloc(4,0,8); xp32(p,4,w); }
/* ConfigureWindow value-mask: CWX is bit 0, CWY bit 1, width bit 2,
   height bit 3 - the bits are not offset by one the way window attributes are */
static void xmove_resize(uint32_t w,int x,int y,int ww,int hh){
    uint8_t *p=xalloc(12,0,28);
    xp16(p,8,0x000F);
    xp32(p,4,w); xp32(p,12,x); xp32(p,16,y); xp32(p,20,ww); xp32(p,24,hh);
}
static void xset_title(uint32_t w,const char *t){
    /* ChangeProperty(window, WM_NAME, STRING, 8, n, t); WM_NAME is predefined
       atom 39 and STRING is 31 - both are fixed by the protocol, not interned */
    int n=strlen(t); uint8_t *p=xalloc(18,0,24+n);
    xp32(p,4,w); xp32(p,8,39); xp32(p,12,31); p[16]=8; xp32(p,20,n);
    memcpy(p+24,t,n);
}
static uint32_t xintern(const char *name);
static void xset_delete_protocol(uint32_t w){
    /* WM_PROTOCOLS is not a predefined atom, so it has to be interned; the
       window manager only offers a polite close when this property exists */
    static uint32_t proto, del;
    if (!proto){ proto=xintern("WM_PROTOCOLS"); del=xintern("WM_DELETE_WINDOW"); }
    if (!proto || !del) return;
    uint8_t *p=xalloc(18,0,28);
    xp32(p,4,w); xp32(p,8,proto); xp32(p,12,4); p[16]=32; xp32(p,20,1); xp32(p,24,del);
}
static uint32_t xcreate_gc(uint32_t d,uint32_t fg,uint32_t bg){
    uint32_t id=xid(); uint8_t *p=xalloc(55,0,24); xp32(p,4,id); xp32(p,8,d); xp32(p,12,(1<<2)|(1<<3)); xp32(p,16,fg); xp32(p,20,bg); return id;
}
static void xset_colors(uint32_t gc,uint32_t fg,uint32_t bg){
    uint8_t *p=xalloc(56,0,20); xp32(p,4,gc); xp32(p,8,(1<<2)|(1<<3)); xp32(p,12,fg); xp32(p,16,bg);
}
static int xread_reply(uint8_t *rep);
/* AllocColor: 16-bit RGB in, the server's pixel value out. Works on TrueColor
   and PseudoColor visuals alike, unlike assuming a 24-bit layout. */
static uint32_t xalloc_color(int r,int g,int b){
    uint8_t *p=xalloc(84,0,16);
    xp32(p,4,X.cmap); xp16(p,8,r); xp16(p,10,g); xp16(p,12,b);
    xflush();
    /* the reply shares the socket with events, so it has to go through the
       parking queue like every other reply */
    uint8_t rep[32]; if (xread_reply(rep)<0) return 0;
    return xg32(rep,16);          /* pixel comes after the 16-bit r/g/b echo */
}
static void xset_font(uint32_t gc,const char *name){
    uint32_t f=xid(); int n=strlen(name); uint8_t *p=xalloc(45,0,12+n); xp32(p,4,f); xp16(p,8,n); memcpy(p+12,name,n);
    p=xalloc(56,0,16); xp32(p,4,gc); xp32(p,8,1u<<14); xp32(p,12,f);
}
static void xset_linewidth(uint32_t gc,int w){ uint8_t *p=xalloc(56,0,16); xp32(p,4,gc); xp32(p,8,1<<4); xp32(p,12,w); }
static void xfill_rect(uint32_t d,uint32_t gc,int x,int y,int w,int h){
    uint8_t *p=xalloc(70,0,20); xp32(p,4,d); xp32(p,8,gc); xp16(p,12,x); xp16(p,14,y); xp16(p,16,w); xp16(p,18,h);
}
static void xfill_color(uint32_t d,uint32_t gc,uint32_t px,int x,int y,int w,int h){
    xset_colors(gc,px,px); xfill_rect(d,gc,x,y,w,h);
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
static void xselect_input(uint32_t w,uint32_t mask){
    uint8_t *p=xalloc(2,0,16); xp32(p,4,w); xp32(p,8,1u<<11); xp32(p,12,mask);
}
static void xcopy_area(uint32_t dst,uint32_t gc,uint32_t src,
                       int sx,int sy,int w,int h,int dx,int dy){
    uint8_t *p=xalloc(62,0,28);
    xp32(p,4,src); xp32(p,8,dst); xp32(p,12,gc);
    xp16(p,16,sx); xp16(p,18,sy); xp16(p,20,dx); xp16(p,22,dy);
    xp16(p,24,w); xp16(p,26,h);
}


/* ---- pixmaps, bitmaps, root background ---------------------------------- */
static uint32_t xcreate_pixmap(uint32_t d,int w,int h,int depth){
    uint32_t id=xid(); uint8_t *p=xalloc(53,depth,16);
    xp32(p,4,id); xp32(p,8,d); xp16(p,12,w); xp16(p,14,h); return id;
}
static void xfree_pixmap(uint32_t pm){ uint8_t *p=xalloc(54,0,8); xp32(p,4,pm); }
/* XYBitmap: one bit per pixel, MSB first, rows padded to 8 bits */
static void xput_bitmap(uint32_t pm,uint32_t gc,const uint8_t *bits,int w,int h){
    int stride=(w+7)/8;
    /* the request carries the depth twice: in the header and in the body.
       A header depth of 0 is a BadMatch, which leaves the bitmap uninitialised. */
    uint8_t *p=xalloc(72,1,24+stride*h);
    xp32(p,4,pm); xp32(p,8,gc); xp16(p,12,w); xp16(p,14,h);
    p[20]=0; p[21]=1;                       /* left-pad 0, depth 1 */
    memcpy(p+24,bits,stride*h);
}
static void xset_stipple(uint32_t gc,uint32_t pm){
    uint8_t *p=xalloc(56,0,16); xp32(p,4,gc); xp32(p,8,1u<<11); xp32(p,12,pm);
}
static void xset_stipple_origin(uint32_t gc,int x,int y){
    uint8_t *p=xalloc(56,0,20); xp32(p,4,gc); xp32(p,8,(1u<<12)|(1u<<13)); xp32(p,12,x); xp32(p,16,y);
}
static void xset_fillstyle(uint32_t gc,int fs){
    uint8_t *p=xalloc(56,0,16); xp32(p,4,gc); xp32(p,8,1u<<8); xp32(p,12,fs);
}
/* give a window a background pixmap of the same depth: the server then
   repaints exposed regions itself, so dragging windows leaves no black trail */
static void xset_bg_pixmap(uint32_t w,uint32_t pm){
    uint8_t *p=xalloc(2,0,16); xp32(p,4,w); xp32(p,8,1u<<0); xp32(p,12,pm);
}
static void xset_root_pixmap(uint32_t pm){ xset_bg_pixmap(X.root,pm); }
/* push a window to the bottom of the stack. ConfigureWindow's value-mask is a
   CARD16 at 8 followed by two pad bytes, so the value list starts at 12, the
   same place xmove_resize puts its four. StackMode Below is 1. */
static void xlower_window(uint32_t w){
    uint8_t *p=xalloc(12,0,16);
    xp32(p,4,w); xp16(p,8,1u<<6); xp32(p,12,1);
}
static void xraise_window(uint32_t w){
    uint8_t *p=xalloc(12,0,16);
    xp32(p,4,w); xp16(p,8,1u<<6); xp32(p,12,0);   /* StackMode Above */
}


/* ---- synchronous requests -------------------------------------------------
   Replies arrive on the same socket as events, so anything that waits for a
   reply must park events it reads on the way. xqn holds up to four. */
static uint8_t xq[64][32]; static int xqn;

static int xread_reply(uint8_t *rep){
    for (;;){
        uint8_t b[32];
        if (xread_exact(b,32)<0) return -1;
        if (b[0]==1){ memcpy(rep,b,32); return 0; }
        if (b[0]!=0 && xqn<64){ memcpy(xq[xqn++],b,32); }
    }
}
static uint32_t xintern(const char *name){
    int n=strlen(name); uint8_t *p=xalloc(16,0,8+n); xp16(p,4,n); memcpy(p+8,name,n);
    xflush();
    uint8_t r[32]; if (xread_reply(r)<0) return 0;
    return xg32(r,8);
}
static void xset_prop32(uint32_t w,uint32_t prop,uint32_t type,const uint32_t *v,int n){
    uint8_t *p=xalloc(18,0,24+4*n);
    xp32(p,4,w); xp32(p,8,prop); xp32(p,12,type); p[16]=32; xp32(p,20,n);
    for (int i=0;i<n;i++) xp32(p,24+4*i,v[i]);
}
/* SendEvent with a ClientMessage (code 33, format 32). dest is usually the
   root; w is the window the message is about. */
/* WM_NORMAL_HINTS with USPosition|USSize: without it a window manager is free
   to ignore the coordinates passed to CreateWindow and place the window itself */
static void xset_normal_hints(uint32_t w,int x,int y,int ww,int hh){
    uint32_t v[18]; memset(v,0,sizeof v);
    v[0]=3; v[1]=(uint32_t)x; v[2]=(uint32_t)y; v[3]=(uint32_t)ww; v[4]=(uint32_t)hh;
    v[5]=(uint32_t)ww; v[6]=(uint32_t)hh; v[7]=(uint32_t)ww; v[8]=(uint32_t)hh;
    xset_prop32(w,40,41,v,18);          /* WM_NORMAL_HINTS, WM_SIZE_HINTS */
}
/* WM_HINTS with InputHint false: clicks on a dock must not move focus there */
static void xset_no_input(uint32_t w){
    uint32_t v[9]; memset(v,0,sizeof v);
    v[0]=1; v[1]=0;
    xset_prop32(w,35,0,v,9);            /* WM_HINTS, no type */
}
static void xsend_msg(uint32_t dest,uint32_t w,uint32_t type,uint32_t mask,const uint32_t *d){
    uint8_t *p=xalloc(25,0,44);
    xp32(p,4,dest); xp32(p,8,mask);
    p[12]=33; p[13]=32;
    xp32(p,16,w); xp32(p,20,type);
    for (int i=0;i<5;i++) xp32(p,24+4*i,d[i]);
}
/* format 0 = AnyPropertyType; returns the format (8/16/32) or -1 */
static int xgetprop(uint32_t w,uint32_t prop,uint32_t type,int maxlong,uint8_t **out,uint32_t *n){
    uint8_t *p=xalloc(20,0,24);
    xp32(p,4,w); xp32(p,8,prop); xp32(p,12,type); xp32(p,16,0); xp32(p,20,maxlong);
    xflush();
    uint8_t r[32]; if (xread_reply(r)<0) return -1;
    uint32_t bytes=xg32(r,4)*4; *n=xg32(r,16);
    uint8_t *d=malloc(bytes+1); d[bytes]=0;
    if (bytes && xread_exact(d,bytes)<0){ free(d); *out=NULL; return -1; }
    *out=d; return r[1];
}
/* QueryTree. The reply carries the first three children inline and the rest
   in the continuation, so both halves have to be stitched back together. */
static int xquery_tree(uint32_t w,uint32_t *root,uint32_t *parent,uint32_t **kids,uint32_t *n){
    uint8_t *p=xalloc(15,0,8); xp32(p,4,w); xflush();
    uint8_t r[32]; if (xread_reply(r)<0) return -1;
    uint32_t bytes=xg32(r,4)*4;
    uint8_t *d=malloc(bytes+1);
    if (bytes && xread_exact(d,bytes)<0){ free(d); return -1; }
    /* QueryTree has no children inline: the 32-byte header is root, parent and
       a count, and every id lives in the continuation */
    uint32_t cnt=xg16(r,16);
    uint32_t *k=malloc(4*(cnt?cnt:1));
    for (uint32_t i=0; i<cnt; i++) k[i]=xg32(d,4*i);
    free(d);
    if (root) *root=xg32(r,8);
    if (parent) *parent=xg32(r,12);
    *kids=k; *n=cnt; return 0;
}
/* GrabPointer. The reply must be read: it is a real reply, and leaving it in
   the stream shifts every later synchronous call onto the wrong answer. */
static void xgrab_pointer(uint32_t w,int mask){
    /* owner-events lives in byte 1 of the request; grab-window starts at 4,
       then the event mask at 8 and the two async modes at 10 and 11 */
    uint8_t *p=xalloc(26,0,24);
    p[1]=0;                              /* owner_events: false */
    xp32(p,4,w);
    xp16(p,8,mask);                      /* pointer event mask */
    p[10]=1; p[11]=1;                    /* pointer/keyboard mode: async */
    xflush();
    uint8_t r[32]; xread_reply(r);
}
/* this server keeps the pre-R4 form of UngrabPointer: a four-byte time field
   after the header, so the request is eight bytes and a bare header is a
   BadLength the connection survives but noisily */
static void xungrab_pointer(void){
    uint8_t *p=xalloc(27,0,8);
    xp32(p,4,0);                          /* CurrentTime */
}
/* SetInputFocus(detail, focus, time): detail 1 is RevertToPointerRoot, so when
   the focused window goes away the server hands focus back on its own */
static void xset_input_focus(uint32_t w){
    uint8_t *p=xalloc(42,1,12);
    xp32(p,4,w); xp32(p,8,0);            /* CurrentTime */
}
static int xquery_pointer(uint32_t w,int *rx,int *ry){
    uint8_t *p=xalloc(38,0,8); xp32(p,4,w); xflush();
    uint8_t r[32]; if (xread_reply(r)<0) return -1;
    if (rx) *rx=xg16(r,16); if (ry) *ry=xg16(r,18);
    return 0;
}

/* returns 1 = event in ev[32], 0 = timeout, -1 = connection closed */
static int xnext_event(uint8_t *ev,int timeout_ms){
    if (xqn){ memcpy(ev,xq[0],32); memmove(xq[0],xq[1],32*(xqn-1)); xqn--; return 1; }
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
