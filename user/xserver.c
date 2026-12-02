/* Xnex - a small X11 (protocol 11.0) display server for Nex.
 * Speaks the real X wire protocol over /tmp/.X11-unix/X0, renders into a back buffer
 * and flushes to the linear framebuffer. Includes a built-in window manager. */
#include "nx.h"
#include "font8x16.h"

#define SW 1024
#define SH 768
#define TITLE_H 22
#define BORDER 2
#define PANEL_H 30

typedef struct { uint32_t *px; int w, h; int cx0, cy0, cx1, cy1; } Surf;

struct client { int fd, used, seq, handshaken; uint8_t in[16384]; int inlen; uint8_t *out; int outlen, outcap; uint32_t base; };
struct window {
    uint32_t id; int client; uint32_t parent; int x, y, w, h; int mapped, toplevel, has_bg, override;
    uint32_t bg, mask; Surf s; char title[64]; int wm_delete;
};
struct pixmap { uint32_t id; int client; Surf s; };
struct gc { uint32_t id; int client; uint32_t fg, bg; int lw; };

#define MAXC 24
#define MAXW 160
#define MAXP 96
#define MAXG 256
static struct client cl[MAXC];
static struct window win[MAXW];
static struct pixmap pm[MAXP];
static struct gc gcs[MAXG];
static int zorder[MAXW], nz;       /* top-level window indexes, bottom..top */
static int focus_w=-1;
static int listen_fd=-1, ev_fd=-1;
static uint32_t *fbmem; static struct fbinfo fbi;
static Surf scr;
static int px=SW/2, py=SH/2, btns, modmask, mod_shift, mod_ctrl, mod_alt, caps;
static int dmg_x0=SW, dmg_y0=SH, dmg_x1=0, dmg_y1=0;
static int running=1, menu_open=0;
static uint32_t atom_next=71;
static char atoms[64][32]; static int natoms;
#define ROOT 0x20
#define WM_NAME_ATOM 39
#define A_WM_PROTOCOLS 69
#define A_WM_DELETE 70

/* ---------------- drawing primitives ---------------- */
static inline void put(Surf *s, int x, int y, uint32_t c){
    if (x<s->cx0||x>=s->cx1||y<s->cy0||y>=s->cy1) return;
    s->px[y*s->w+x]=c;
}
static void fillr(Surf *s, int x, int y, int w, int h, uint32_t c){
    int x0=x<s->cx0?s->cx0:x, y0=y<s->cy0?s->cy0:y, x1=x+w>s->cx1?s->cx1:x+w, y1=y+h>s->cy1?s->cy1:y+h;
    for (int j=y0;j<y1;j++){ uint32_t *p=s->px+j*s->w; for (int i=x0;i<x1;i++) p[i]=c; }
}
static void rectr(Surf *s, int x, int y, int w, int h, uint32_t c){
    fillr(s,x,y,w,1,c); fillr(s,x,y+h-1,w,1,c); fillr(s,x,y,1,h,c); fillr(s,x+w-1,y,1,h,c);
}
static void line(Surf *s, int x0, int y0, int x1, int y1, uint32_t c, int lw){
    int dx=x1>x0?x1-x0:x0-x1, dy=y1>y0?y1-y0:y0-y1, sx=x0<x1?1:-1, sy=y0<y1?1:-1, err=dx-dy;
    if (lw<1) lw=1;
    for (;;){
        if (lw==1) put(s,x0,y0,c); else fillr(s,x0-lw/2,y0-lw/2,lw,lw,c);
        if (x0==x1&&y0==y1) break;
        int e2=2*err; if (e2>-dy){ err-=dy; x0+=sx; } if (e2<dx){ err+=dx; y0+=sy; }
    }
}
static int isqrt(int v){ if(v<=0) return 0; int r=0; while((r+1)*(r+1)<=v) r++; return r; }
static void ellipse(Surf *s, int x, int y, int w, int h, uint32_t c, int fill){
    if (w<=0||h<=0) return;
    int rx=w/2, ry=h/2, cx=x+rx, cy=y+ry; if (!ry||!rx){ fillr(s,x,y,w,h,c); return; }
    int prev=-1;
    for (int j=-ry;j<=ry;j++){
        int span=rx*isqrt(ry*ry-j*j)/ry;
        if (fill) fillr(s,cx-span,cy+j,2*span+1,1,c);
        else {
            if (prev<0) fillr(s,cx-span,cy+j,2*span+1,1,c);
            else { int a=span<prev?span:prev, b=span<prev?prev:span; fillr(s,cx-b,cy+j,b-a+1,1,c); fillr(s,cx+a,cy+j,b-a+1,1,c); }
            prev=span;
        }
    }
}
static void polyfill(Surf *s, int16_t *pts, int n, uint32_t c){
    int ymin=1<<30, ymax=-(1<<30);
    for (int i=0;i<n;i++){ if(pts[2*i+1]<ymin) ymin=pts[2*i+1]; if(pts[2*i+1]>ymax) ymax=pts[2*i+1]; }
    for (int y=ymin;y<=ymax;y++){
        int xs[64], k=0;
        for (int i=0;i<n && k<62;i++){
            int j=(i+1)%n, x0=pts[2*i], y0=pts[2*i+1], x1=pts[2*j], y1=pts[2*j+1];
            if (y0==y1) continue;
            if ((y>=y0&&y<y1)||(y>=y1&&y<y0)) xs[k++]=x0+(y-y0)*(x1-x0)/(y1-y0);
        }
        for (int a=1;a<k;a++){ int v=xs[a],b=a-1; while(b>=0&&xs[b]>v){ xs[b+1]=xs[b]; b--; } xs[b+1]=v; }
        for (int a=0;a+1<k;a+=2) fillr(s,xs[a],y,xs[a+1]-xs[a]+1,1,c);
    }
}
static void glyph(Surf *s, int x, int y, unsigned char ch, uint32_t fg, int has_bg, uint32_t bg){
    if (ch>127) ch='?';
    for (int r=0;r<16;r++){
        uint8_t bits=font8x16[ch][r];
        for (int b=0;b<8;b++){
            if (bits&(0x80>>b)) put(s,x+b,y+r,fg); else if (has_bg) put(s,x+b,y+r,bg);
        }
    }
}
static void text(Surf *s, int x, int y_top, const uint8_t *str, int n, uint32_t fg, int has_bg, uint32_t bg){
    for (int i=0;i<n;i++) glyph(s,x+i*8,y_top,str[i],fg,has_bg,bg);
}
static void blit(Surf *d, int dx, int dy, Surf *s, int sx, int sy, int w, int h){
    for (int j=0;j<h;j++){
        int syy=sy+j, dyy=dy+j;
        if (syy<0||syy>=s->h||dyy<d->cy0||dyy>=d->cy1) continue;
        for (int i=0;i<w;i++){
            int sxx=sx+i, dxx=dx+i;
            if (sxx<0||sxx>=s->w||dxx<d->cx0||dxx>=d->cx1) continue;
            d->px[dyy*d->w+dxx]=s->px[syy*s->w+sxx];
        }
    }
}

/* ---------------- damage / compositor ---------------- */
static void damage(int x, int y, int w, int h){
    if (x<0){ w+=x; x=0; } if (y<0){ h+=y; y=0; }
    if (x+w>SW) w=SW-x; if (y+h>SH) h=SH-y;
    if (w<=0||h<=0) return;
    if (x<dmg_x0) dmg_x0=x; if (y<dmg_y0) dmg_y0=y;
    if (x+w>dmg_x1) dmg_x1=x+w; if (y+h>dmg_y1) dmg_y1=y+h;
}
static struct window *wfind(uint32_t id){ for (int i=0;i<MAXW;i++) if (win[i].id==id && id) return &win[i]; return NULL; }
static int widx(struct window *w){ return (int)(w-win); }
static void abs_pos(struct window *w, int *ax, int *ay){
    int x=0,y=0;
    while (w){ x+=w->x; y+=w->y; if (w->toplevel){ break; } w=wfind(w->parent); }
    *ax=x; *ay=y;
}
static void frame_rect(struct window *w, int *x, int *y, int *fw, int *fh){
    if (w->override){ *x=w->x; *y=w->y; *fw=w->w; *fh=w->h; return; }
    *x=w->x-BORDER; *y=w->y-TITLE_H-BORDER; *fw=w->w+2*BORDER; *fh=w->h+TITLE_H+2*BORDER;
}
static void damage_window(struct window *w){
    struct window *t=w; while (t && !t->toplevel) t=wfind(t->parent);
    if (!t||!t->mapped) return;
    int x,y,fw,fh; frame_rect(t,&x,&y,&fw,&fh); damage(x,y,fw,fh);
}
static int viewable(struct window *w){
    while (w){ if (!w->mapped) return 0; if (w->toplevel) return 1; w=wfind(w->parent); }
    return 0;
}

static const char *menu_items[]={"Terminal","Clock","Editor","Exit X"};
static const char *menu_cmds[]={"/bin/xterm","/bin/xclock","/bin/xedit",NULL};
#define NMENU 4

static void draw_cursor(Surf *s){
    static const char *arrow[]={
        "X           ","XX          ","X.X         ","X..X        ","X...X       ","X....X      ","X.....X     ","X......X    ",
        "X.......X   ","X........X  ","X.....XXXXX ","X..X..X     ","X.X X..X    ","XX  X..X    ","X    X..X   ","     X..X   ","      XX    "};
    for (int j=0;j<17;j++) for (int i=0;i<12;i++){ char c=arrow[j][i]; if(c=='X') put(s,px+i,py+j,0x000000); else if(c=='.') put(s,px+i,py+j,0xFFFFFF); }
}
static void panel_task_rect(int idx,int *x,int *w){ *x=84+idx*130; *w=124; }
static void draw_window_tree(Surf *s, struct window *w, int ax, int ay){
    /* draw w's content at (ax,ay) then children */
    if (!w->mapped) return;
    blit(s,ax,ay,&w->s,0,0,w->w,w->h);
    for (int i=0;i<MAXW;i++) if (win[i].id && win[i].parent==w->id && win[i].mapped)
        draw_window_tree(s,&win[i],ax+win[i].x,ay+win[i].y);
}
static void compose(void){
    if (dmg_x1<=dmg_x0||dmg_y1<=dmg_y0) return;
    scr.cx0=dmg_x0; scr.cy0=dmg_y0; scr.cx1=dmg_x1; scr.cy1=dmg_y1;
    /* desktop */
    for (int y=dmg_y0;y<dmg_y1;y++){
        uint32_t c=0x0A2A4A+(((y*40/SH)<<8)|((y*60/SH)<<16)|(y*30/SH));
        for (int x=dmg_x0;x<dmg_x1;x++) scr.px[y*SW+x]=c;
    }
    if (dmg_y0<60 && dmg_x0<300){ const char *l="Nex  X11"; text(&scr,20,18,(const uint8_t*)l,strlen(l),0x6F93C9,0,0); }
    for (int zi=0;zi<nz;zi++){
        struct window *w=&win[zorder[zi]];
        if (!w->mapped) continue;
        int ax=w->x, ay=w->y;
        if (!w->override){
            int fx,fy,fw,fh; frame_rect(w,&fx,&fy,&fw,&fh);
            int act=(zorder[zi]==focus_w);
            fillr(&scr,fx,fy,fw,fh,act?0x3A6EA5:0x6B7280);
            fillr(&scr,fx,fy,fw,TITLE_H+BORDER,act?0x2A5DB0:0x555B66);
            rectr(&scr,fx,fy,fw,fh,0x101820);
            text(&scr,fx+8,fy+3,(const uint8_t*)w->title,strlen(w->title),0xFFFFFF,0,0);
            int bx=fx+fw-TITLE_H-1; fillr(&scr,bx,fy+3,TITLE_H-4,TITLE_H-4,0xC0392B); text(&scr,bx+4,fy+3,(const uint8_t*)"x",1,0xFFFFFF,0,0);
        }
        draw_window_tree(&scr,w,ax,ay);
    }
    /* panel */
    fillr(&scr,0,SH-PANEL_H,SW,PANEL_H,0x1E2633); fillr(&scr,0,SH-PANEL_H,SW,1,0x4A5A78);
    fillr(&scr,4,SH-PANEL_H+4,70,PANEL_H-8,menu_open?0x3A6EA5:0x2D6A4F);
    text(&scr,24,SH-PANEL_H+7,(const uint8_t*)"Nex",3,0xFFFFFF,0,0);
    for (int zi=0,k=0;zi<nz;zi++){
        struct window *w=&win[zorder[zi]]; if (w->override) continue;
        int tx,tw; panel_task_rect(k++,&tx,&tw);
        fillr(&scr,tx,SH-PANEL_H+4,tw,PANEL_H-8,zorder[zi]==focus_w?0x3A6EA5:0x38425A);
        char t[16]; strncpy(t,w->title,14); t[14]=0; text(&scr,tx+6,SH-PANEL_H+7,(const uint8_t*)t,strlen(t),0xFFFFFF,0,0);
    }
    { int t=time()%86400; char b[16]; snprintf(b,16,"%02d:%02d:%02d",t/3600,t%3600/60,t%60); text(&scr,SW-80,SH-PANEL_H+7,(const uint8_t*)b,8,0xDDE6F5,0,0); }
    if (menu_open){
        int mh=NMENU*24+8, my=SH-PANEL_H-mh;
        fillr(&scr,4,my,160,mh,0x2B3448); rectr(&scr,4,my,160,mh,0x6F93C9);
        for (int i=0;i<NMENU;i++){
            int hov=(px>=4&&px<164&&py>=my+4+i*24&&py<my+28+i*24);
            if (hov) fillr(&scr,6,my+4+i*24,156,22,0x3A6EA5);
            text(&scr,16,my+8+i*24,(const uint8_t*)menu_items[i],strlen(menu_items[i]),0xFFFFFF,0,0);
        }
    }
    draw_cursor(&scr);
    for (int y=dmg_y0;y<dmg_y1;y++) memcpy(fbmem+y*(fbi.pitch/4)+dmg_x0,scr.px+y*SW+dmg_x0,(dmg_x1-dmg_x0)*4);
    dmg_x0=SW; dmg_y0=SH; dmg_x1=0; dmg_y1=0;
}

/* ---------------- client I/O ---------------- */
static void cq(int c, const void *d, int n){
    struct client *k=&cl[c];
    if (k->outlen+n>k->outcap){ k->outcap=(k->outlen+n)*2+256; k->out=realloc(k->out,k->outcap); }
    memcpy(k->out+k->outlen,d,n); k->outlen+=n;
}
static void cflush(int c){
    struct client *k=&cl[c];
    while (k->outlen>0){
        int n=write(k->fd,k->out,k->outlen);
        if (n<=0) break;
        memmove(k->out,k->out+n,k->outlen-n); k->outlen-=n;
    }
}
static void put16(uint8_t *b,int o,int v){ b[o]=v&255; b[o+1]=(v>>8)&255; }
static void put32(uint8_t *b,int o,uint32_t v){ b[o]=v&255; b[o+1]=(v>>8)&255; b[o+2]=(v>>16)&255; b[o+3]=v>>24; }
static int g16(const uint8_t *b,int o){ return b[o]|(b[o+1]<<8); }
static int gs16(const uint8_t *b,int o){ return (int16_t)(b[o]|(b[o+1]<<8)); }
static uint32_t g32(const uint8_t *b,int o){ return b[o]|(b[o+1]<<8)|(b[o+2]<<16)|((uint32_t)b[o+3]<<24); }

static void send_error(int c, int code, uint32_t val, int minor, int major, int seq){
    uint8_t e[32]; memset(e,0,32); e[0]=0; e[1]=code; put16(e,2,seq); put32(e,4,val); put16(e,8,minor); e[10]=major; cq(c,e,32);
}
static void send_event(int c, uint8_t *ev){ put16(ev,2,cl[c].seq); cq(c,ev,32); }

static int mask_for(int type){
    switch(type){ case 2: return 1; case 3: return 2; case 4: return 4; case 5: return 8; case 6: return 1<<6; case 12: return 1<<15; case 22: case 19: case 17: return 1<<17; }
    return 0;
}
/* deliver an event to window (propagating up) whose owner selected for it */
static void deliver(struct window *w, uint8_t *ev, int type, int force_self){
    int m=mask_for(type);
    int btnmotion=(type==6 && (btns&7));
    while (w){
        if (w->client>=0 && ((w->mask&m) || (btnmotion && (w->mask&((1<<13)|(1<<8)|(1<<9)|(1<<10)))) || force_self)){
            put32(ev,12,w->id); send_event(w->client,ev); return;
        }
        if (w->toplevel) break;
        w=wfind(w->parent);
    }
}
static struct window *deepest_at(struct window *top, int ax, int ay, int x, int y, int *ox, int *oy){
    struct window *best=top; int bx=x-ax, by=y-ay;
    for (;;){
        struct window *nx=NULL; int nax=0, nay=0;
        for (int i=0;i<MAXW;i++){
            struct window *c=&win[i];
            if (!c->id||c->parent!=best->id||!c->mapped) continue;
            int cx=ax+c->x, cy=ay+c->y;
            if (x>=cx&&x<cx+c->w&&y>=cy&&y<cy+c->h){ nx=c; nax=cx; nay=cy; }
        }
        if (!nx) break;
        best=nx; ax=nax; ay=nay; bx=x-ax; by=y-ay;
    }
    *ox=bx; *oy=by; return best;
}
static int top_at(int x, int y){
    for (int zi=nz-1;zi>=0;zi--){
        struct window *w=&win[zorder[zi]]; if(!w->mapped) continue;
        int fx,fy,fw,fh; frame_rect(w,&fx,&fy,&fw,&fh);
        if (x>=fx&&x<fx+fw&&y>=fy&&y<fy+fh) return zorder[zi];
    }
    return -1;
}
static void fill_event_common(uint8_t *ev,int type,int detail){
    memset(ev,0,32); ev[0]=type; ev[1]=detail; put32(ev,4,ticks()*10); put32(ev,8,ROOT);
    put16(ev,20,px); put16(ev,22,py); put16(ev,28,modmask|((btns&1)<<8)|((btns&2)<<8)|((btns&4)<<8)); ev[30]=1;
}
static void pointer_event(int type, int detail){
    int ti=top_at(px,py); if (ti<0) return;
    struct window *t=&win[ti]; int ax,ay; abs_pos(t,&ax,&ay);
    if (px<ax||px>=ax+t->w||py<ay||py>=ay+t->h) return;
    int ox,oy; struct window *d=deepest_at(t,ax,ay,px,py,&ox,&oy);
    uint8_t ev[32]; fill_event_common(ev,type,detail);
    put16(ev,24,ox); put16(ev,26,oy);
    deliver(d,ev,type,0);
}
static void key_event(int type, int keycode){
    if (focus_w<0) return;
    struct window *t=&win[focus_w]; int ax,ay; abs_pos(t,&ax,&ay);
    int ox=0,oy=0; struct window *d=t;
    if (px>=ax&&px<ax+t->w&&py>=ay&&py<ay+t->h) d=deepest_at(t,ax,ay,px,py,&ox,&oy);
    uint8_t ev[32]; fill_event_common(ev,type,keycode); put16(ev,24,ox); put16(ev,26,oy);
    deliver(d,ev,type,0);
}
static void send_expose(struct window *w){
    if (w->client<0||!(w->mask&(1<<15))) return;
    uint8_t ev[32]; memset(ev,0,32); ev[0]=12; put32(ev,4,w->id); put16(ev,12,w->w); put16(ev,14,w->h);
    send_event(w->client,ev);
}
static void raise_top(int idx){
    int pos=-1; for (int i=0;i<nz;i++) if (zorder[i]==idx) pos=i;
    if (pos<0) return;
    for (int i=pos;i<nz-1;i++) zorder[i]=zorder[i+1];
    zorder[nz-1]=idx;
}
static void set_focus(int idx){ if (focus_w!=idx){ focus_w=idx; damage(0,0,SW,SH); } }

/* ---------------- resources ---------------- */
static struct window *wnew(uint32_t id){ for (int i=0;i<MAXW;i++) if(!win[i].id){ memset(&win[i],0,sizeof win[i]); win[i].id=id; return &win[i]; } return NULL; }
static void surf_init(Surf *s,int w,int h,uint32_t fill){
    if (w<1) w=1; if (h<1) h=1;
    s->w=w; s->h=h; s->px=malloc((size_t)w*h*4); s->cx0=0; s->cy0=0; s->cx1=w; s->cy1=h;
    if (s->px) for (int i=0;i<w*h;i++) s->px[i]=fill;
}
static void wdestroy(struct window *w);
static void wdestroy_children(uint32_t id){
    for (int i=0;i<MAXW;i++) if (win[i].id && win[i].parent==id) wdestroy(&win[i]);
}
static void wdestroy(struct window *w){
    wdestroy_children(w->id);
    int idx=widx(w);
    if (w->toplevel){ damage_window(w); for (int i=0;i<nz;i++) if (zorder[i]==idx){ for(int j=i;j<nz-1;j++) zorder[j]=zorder[j+1]; nz--; break; } }
    if (focus_w==idx) focus_w=nz?zorder[nz-1]:-1;
    if (w->s.px) free(w->s.px);
    memset(w,0,sizeof *w);
}
static struct gc *gfind(uint32_t id){ for (int i=0;i<MAXG;i++) if (gcs[i].id==id&&id) return &gcs[i]; return NULL; }
static struct pixmap *pfind(uint32_t id){ for (int i=0;i<MAXP;i++) if (pm[i].id==id&&id) return &pm[i]; return NULL; }
static Surf *drawable(uint32_t id, struct window **wo){
    struct window *w=wfind(id); if (w){ if(wo) *wo=w; return &w->s; }
    struct pixmap *p=pfind(id); if (p){ if(wo) *wo=NULL; return &p->s; }
    if (id==ROOT){ if(wo) *wo=NULL; return &scr; }
    return NULL;
}
static void client_close(int c){
    struct client *k=&cl[c];
    for (int i=0;i<MAXW;i++) if (win[i].id && win[i].client==c) wdestroy(&win[i]);
    for (int i=0;i<MAXP;i++) if (pm[i].id && pm[i].client==c){ free(pm[i].s.px); memset(&pm[i],0,sizeof pm[i]); }
    for (int i=0;i<MAXG;i++) if (gcs[i].id && gcs[i].client==c) memset(&gcs[i],0,sizeof gcs[i]);
    close(k->fd); if (k->out) free(k->out); memset(k,0,sizeof *k);
    damage(0,0,SW,SH);
}
static int atom_intern(const char *n, int len, int create){
    static const char *std[]={0,"PRIMARY","SECONDARY","ARC","ATOM","BITMAP","CARDINAL","COLORMAP","CURSOR","CUT_BUFFER0","CUT_BUFFER1","CUT_BUFFER2","CUT_BUFFER3","CUT_BUFFER4","CUT_BUFFER5","CUT_BUFFER6","CUT_BUFFER7","DRAWABLE","FONT","INTEGER","PIXMAP","POINT","RECTANGLE","RESOURCE_MANAGER","RGB_COLOR_MAP","RGB_BEST_MAP","RGB_BLUE_MAP","RGB_DEFAULT_MAP","RGB_GRAY_MAP","RGB_GREEN_MAP","RGB_RED_MAP","STRING","VISUALID","WINDOW","WM_COMMAND","WM_HINTS","WM_CLIENT_MACHINE","WM_ICON_NAME","WM_ICON_SIZE","WM_NAME","WM_NORMAL_HINTS","WM_SIZE_HINTS","WM_ZOOM_HINTS","MIN_SPACE","NORM_SPACE","MAX_SPACE","END_SPACE","SUPERSCRIPT_X","SUPERSCRIPT_Y","SUBSCRIPT_X","SUBSCRIPT_Y","UNDERLINE_POSITION","UNDERLINE_THICKNESS","STRIKEOUT_ASCENT","STRIKEOUT_DESCENT","ITALIC_ANGLE","X_HEIGHT","QUAD_WIDTH","WEIGHT","POINT_SIZE","RESOLUTION","COPYRIGHT","NOTICE","FONT_NAME","FAMILY_NAME","FULL_NAME","CAP_HEIGHT","WM_CLASS","WM_TRANSIENT_FOR","WM_PROTOCOLS","WM_DELETE_WINDOW"};
    for (int i=1;i<=70;i++) if ((int)strlen(std[i])==len && !memcmp(std[i],n,len)) return i;
    for (int i=0;i<natoms;i++) if ((int)strlen(atoms[i])==len && !memcmp(atoms[i],n,len)) return 71+i;
    if (!create || natoms>=64 || len>31) return 0;
    memcpy(atoms[natoms],n,len); atoms[natoms][len]=0; return 71+natoms++;
}
static uint32_t named_color(const uint8_t *n, int len, int *ok){
    char b[32]; if (len>31) len=31; for(int i=0;i<len;i++) b[i]=tolower(n[i]); b[len]=0; *ok=1;
    if (b[0]=='#' && len==7){ uint32_t v=0; for(int i=1;i<7;i++){ int d=b[i]<='9'?b[i]-'0':b[i]-'a'+10; v=v*16+d; } return v; }
    static const struct { const char *n; uint32_t c; } t[]={{"black",0},{"white",0xFFFFFF},{"red",0xFF0000},{"green",0x00FF00},{"blue",0x0000FF},
        {"yellow",0xFFFF00},{"cyan",0x00FFFF},{"magenta",0xFF00FF},{"gray",0xBEBEBE},{"grey",0xBEBEBE},{"orange",0xFFA500},{"darkgreen",0x006400},
        {"navy",0x000080},{"purple",0xA020F0},{"brown",0xA52A2A},{"pink",0xFFC0CB},{"lightgray",0xD3D3D3},{"darkgray",0xA9A9A9},{"gold",0xFFD700}};
    for (unsigned i=0;i<sizeof t/sizeof *t;i++) if(!strcmp(t[i].n,b)) return t[i].c;
    *ok=0; return 0;
}

/* keyboard mapping: keycode (evdev+8) -> keysyms */
static const char km[]="\0\0331234567890-=\b\tqwertyuiop[]\n\0asdfghjkl;'`\0\\zxcvbnm,./\0*\0 ";
static const char kms[]="\0\033!@#$%^&*()_+\b\tQWERTYUIOP{}\n\0ASDFGHJKL:\"~\0|ZXCVBNM<>?\0*\0 ";
static uint32_t keysym(int ev, int shift){
    switch(ev){ case 1:return 0xFF1B; case 14:return 0xFF08; case 15:return 0xFF09; case 28:return 0xFF0D; case 96:return 0xFF8D;
      case 42:return 0xFFE1; case 54:return 0xFFE2; case 29:return 0xFFE3; case 97:return 0xFFE4; case 56:return 0xFFE9; case 100:return 0xFFEA; case 58:return 0xFFE5;
      case 105:return 0xFF51; case 103:return 0xFF52; case 106:return 0xFF53; case 108:return 0xFF54; case 102:return 0xFF50; case 107:return 0xFF57;
      case 111:return 0xFFFF; case 104:return 0xFF55; case 109:return 0xFF56; case 110:return 0xFF63; case 87:return 0xFFC8; case 88:return 0xFFC9; }
    if (ev>=59&&ev<=68) return 0xFFBEu + (uint32_t)(ev-59);
    if (ev<(int)sizeof km-1){ char c=shift?kms[ev]:km[ev]; if (c && ev!=14 && ev!=15 && ev!=28 && ev!=1) return (uint8_t)c; }
    return 0;
}

/* ---------------- request processing ---------------- */
static void start_program(const char *path){
    int pid=fork();
    if (pid==0){
        for (int i=3;i<32;i++) close(i);
        char *a[]={(char*)path,NULL}; execve(path,a); exit(1);
    }
}
static void reply_hdr(uint8_t *r,int data,int seq,int extra_words){ memset(r,0,32); r[0]=1; r[1]=data; put16(r,2,seq); put32(r,4,extra_words); }

static void apply_win_attrs(struct window *w, uint32_t mask, const uint8_t *v){
    int o=0;
    for (int bit=0;bit<15;bit++) if (mask&(1u<<bit)){
        uint32_t val=g32(v,o); o+=4;
        if (bit==1){ w->bg=val; w->has_bg=1; }
        else if (bit==9) w->override=val;
        else if (bit==11) w->mask=val;
    }
}
static void apply_gc(struct gc *g, uint32_t mask, const uint8_t *v){
    int o=0;
    for (int bit=0;bit<23;bit++) if (mask&(1u<<bit)){
        uint32_t val=g32(v,o); o+=4;
        if (bit==2) g->fg=val; else if (bit==3) g->bg=val; else if (bit==4) g->lw=val;
    }
}
static void clear_window(struct window *w){ fillr(&w->s,0,0,w->w,w->h,w->has_bg?w->bg:0xFFFFFF); }

static void handle_request(int c, uint8_t *r, int len){
    struct client *k=&cl[c]; int op=r[0], seq=k->seq; uint8_t rep[64];
    struct window *w; struct window *dw=NULL; Surf *d; struct gc *g;
    switch (op){
    case 1: { /* CreateWindow */
        uint32_t id=g32(r,4), par=g32(r,8);
        w=wnew(id); if(!w){ send_error(c,11,id,0,op,seq); break; }
        w->client=c; w->parent=par; w->x=gs16(r,12); w->y=gs16(r,14); w->w=g16(r,16); w->h=g16(r,18);
        if (!w->w) w->w=1; if (!w->h) w->h=1;
        w->toplevel=(par==ROOT);
        apply_win_attrs(w,g32(r,28),r+32);
        surf_init(&w->s,w->w,w->h,w->has_bg?w->bg:0xFFFFFF);
        strcpy(w->title,"untitled");
        if (w->toplevel){ if (w->x<=0 && !w->override) w->x=40+(nz%8)*30+BORDER; if (w->y<TITLE_H+BORDER && !w->override) w->y=40+(nz%8)*30+TITLE_H+BORDER; zorder[nz++]=widx(w); }
        break; }
    case 2: w=wfind(g32(r,4)); if (w) apply_win_attrs(w,g32(r,8),r+12); break;
    case 3: w=wfind(g32(r,4));
        if (!w){ send_error(c,3,g32(r,4),0,op,seq); break; }
        reply_hdr(rep,0,seq,3); put32(rep,8,0x22); put16(rep,12,1); put32(rep,32,0);
        rep[26]=viewable(w)?2:(w->mapped?1:0); rep[27]=w->override; put32(rep,28,0x21); put32(rep,32,w->mask); put32(rep,36,w->mask);
        cq(c,rep,44); break;
    case 4: w=wfind(g32(r,4)); if (w){ if(w->toplevel) damage_window(w); wdestroy(w); } break;
    case 8: case 9: w=wfind(g32(r,4)); if (!w) break;
        w->mapped=1;
        if (w->toplevel){ raise_top(widx(w)); if (!w->override) set_focus(widx(w)); }
        clear_window(w);
        { uint8_t ev[32]; memset(ev,0,32); ev[0]=19; put32(ev,4,w->id); put32(ev,8,w->id); if(w->mask&(1<<17)) send_event(c,ev); }
        send_expose(w);
        for (int i=0;i<MAXW;i++) if (win[i].id && win[i].parent==w->id && win[i].mapped){ clear_window(&win[i]); send_expose(&win[i]); }
        damage_window(w); break;
    case 10: w=wfind(g32(r,4)); if (w){ damage_window(w); w->mapped=0; if (focus_w==widx(w)) focus_w=-1; } break;
    case 12: w=wfind(g32(r,4)); if (!w) break; {
        int m=g16(r,8), o=12; damage_window(w);
        int nw=w->w, nh=w->h;
        for (int bit=0;bit<7;bit++) if (m&(1<<bit)){ int v=(int)g32(r,o); o+=4;
            if (bit==0) w->x=(int16_t)v; else if (bit==1) w->y=(int16_t)v; else if (bit==2) nw=v; else if (bit==3) nh=v; }
        if (nw<1) nw=1; if (nh<1) nh=1;
        if (nw!=w->w||nh!=w->h){ free(w->s.px); w->w=nw; w->h=nh; surf_init(&w->s,nw,nh,w->has_bg?w->bg:0xFFFFFF); send_expose(w); }
        damage_window(w); }
        break;
    case 14: d=drawable(g32(r,4),&dw);
        if (!d){ send_error(c,9,g32(r,4),0,op,seq); break; }
        reply_hdr(rep,24,seq,0); put32(rep,8,ROOT);
        put16(rep,12,dw?dw->x:0); put16(rep,14,dw?dw->y:0); put16(rep,16,d->w); put16(rep,18,d->h); cq(c,rep,32); break;
    case 15: reply_hdr(rep,0,seq,0); put32(rep,8,ROOT); put32(rep,12,0); put16(rep,16,0); cq(c,rep,32); break;
    case 16: { int n=g16(r,4); reply_hdr(rep,0,seq,0); put32(rep,8,atom_intern((char*)r+8,n,!r[1])); cq(c,rep,32); break; }
    case 17: { uint32_t a=g32(r,4); const char *nm=NULL; char tmp[1]={0};
        if (a>=71 && a-71<(uint32_t)natoms) nm=atoms[a-71]; else if (a==39) nm="WM_NAME"; else if (a==31) nm="STRING"; else nm=tmp;
        int n=strlen(nm), pad=(4-n%4)%4; reply_hdr(rep,0,seq,(n+pad)/4); put16(rep,8,n); cq(c,rep,32); cq(c,nm,n); cq(c,"\0\0\0",pad); break; }
    case 18: w=wfind(g32(r,4)); if (!w) break; {
        uint32_t prop=g32(r,8); int fmt=r[16]; uint32_t n=g32(r,20);
        if (prop==WM_NAME_ATOM && fmt==8){ int l=n>63?63:n; memcpy(w->title,r+24,l); w->title[l]=0; damage_window(w); damage(0,SH-PANEL_H,SW,PANEL_H); }
        if (prop==A_WM_PROTOCOLS && fmt==32){ for (uint32_t i=0;i<n;i++) if (g32(r,24+4*i)==A_WM_DELETE) w->wm_delete=1; }
        } break;
    case 20: reply_hdr(rep,0,seq,0); cq(c,rep,32); break;
    case 23: reply_hdr(rep,0,seq,0); cq(c,rep,32); break;
    case 38: reply_hdr(rep,1,seq,0); put32(rep,8,ROOT); put16(rep,16,px); put16(rep,18,py);
        { int ax=0,ay=0; w=wfind(g32(r,4)); if (w) abs_pos(w,&ax,&ay); put16(rep,20,px-ax); put16(rep,22,py-ay); }
        put16(rep,24,modmask|((btns&1)<<8)|((btns&2)<<8)|((btns&4)<<8)); cq(c,rep,32); break;
    case 40: { int ax=0,ay=0; w=wfind(g32(r,4)); if (w) abs_pos(w,&ax,&ay); int bx=0,by=0; w=wfind(g32(r,8)); if (w) abs_pos(w,&bx,&by);
        reply_hdr(rep,1,seq,0); put16(rep,12,gs16(r,12)+ax-bx); put16(rep,14,gs16(r,14)+ay-by); cq(c,rep,32); break; }
    case 42: break;
    case 43: reply_hdr(rep,1,seq,0); put32(rep,8,focus_w>=0?win[focus_w].id:1); cq(c,rep,32); break;
    case 44: reply_hdr(rep,0,seq,2); cq(c,rep,32); { uint8_t z[8]={0}; cq(c,z,8); } break;
    case 45: case 46: break;
    case 47: reply_hdr(rep,0,seq,7);
        /* min-bounds, max-bounds: lb 0, rb 8, width 8, ascent 12, descent 4 */
        put16(rep,10,8); put16(rep,12,8); put16(rep,14,12); put16(rep,16,4);
        put16(rep,26,8); put16(rep,28,8); put16(rep,30,12); put16(rep,32,4);
        put16(rep,40,0); put16(rep,42,127); put16(rep,44,32); put16(rep,46,0); rep[51]=1; put16(rep,52,12); put16(rep,54,4); put32(rep,56,0);
        cq(c,rep,60); break;
    case 48: { int n=(len-8)/2-(r[1]?1:0); if(n<0) n=0; reply_hdr(rep,0,seq,0); put16(rep,8,12); put16(rep,10,4); put16(rep,12,12); put16(rep,14,4); put32(rep,16,n*8); put32(rep,20,0); put32(rep,24,n*8); cq(c,rep,32); break; }
    case 49: { const char *nm="fixed"; reply_hdr(rep,0,seq,2); put16(rep,8,1); cq(c,rep,32); uint8_t b[8]={5,'f','i','x','e','d',0,0}; (void)nm; cq(c,b,8); break; }
    case 50: reply_hdr(rep,0,seq,7); cq(c,rep,60); break;
    case 53: { uint32_t id=g32(r,4); for (int i=0;i<MAXP;i++) if(!pm[i].id){ pm[i].id=id; pm[i].client=c; surf_init(&pm[i].s,g16(r,12),g16(r,14),0); break; } break; }
    case 54: { struct pixmap *p=pfind(g32(r,4)); if (p){ free(p->s.px); memset(p,0,sizeof *p); } break; }
    case 55: { uint32_t id=g32(r,4); for (int i=0;i<MAXG;i++) if(!gcs[i].id){ gcs[i].id=id; gcs[i].client=c; gcs[i].fg=0; gcs[i].bg=0xFFFFFF; gcs[i].lw=1; apply_gc(&gcs[i],g32(r,12),r+16); break; } break; }
    case 56: g=gfind(g32(r,4)); if (g) apply_gc(g,g32(r,8),r+12); break;
    case 60: g=gfind(g32(r,4)); if (g) memset(g,0,sizeof *g); break;
    case 61: w=wfind(g32(r,4)); if (!w) break; {
        int x=gs16(r,8), y=gs16(r,10), cw=g16(r,12), ch=g16(r,14); if(!cw) cw=w->w-x; if(!ch) ch=w->h-y;
        fillr(&w->s,x,y,cw,ch,w->has_bg?w->bg:0xFFFFFF); damage_window(w); if (r[1]) send_expose(w); } break;
    case 62: { Surf *sd=drawable(g32(r,4),NULL); d=drawable(g32(r,8),&dw); if(!sd||!d) break;
        if (sd==d){ /* overlapping copy via temp */ int w2=g16(r,24),h2=g16(r,26); uint32_t *t=malloc((size_t)w2*h2*4);
            if(t){ Surf ts={t,w2,h2,0,0,w2,h2}; blit(&ts,0,0,sd,gs16(r,16),gs16(r,18),w2,h2); blit(d,gs16(r,20),gs16(r,22),&ts,0,0,w2,h2); free(t); } }
        else blit(d,gs16(r,20),gs16(r,22),sd,gs16(r,16),gs16(r,18),g16(r,24),g16(r,26));
        if (dw) damage_window(dw); break; }
    case 64: case 65: case 66: case 67: case 68: case 69: case 70: case 71: {
        d=drawable(g32(r,4),&dw); g=gfind(g32(r,8)); if(!d||!g) break;
        int n;
        if (op==64||op==65){ n=(len-12)/4; int cx=0,cy=0; int lx=0,ly=0;
            for (int i=0;i<n;i++){ int x=gs16(r,12+4*i), y=gs16(r,14+4*i);
                if (r[1]==1 && i>0){ x+=cx; y+=cy; } cx=x; cy=y;
                if (op==64) put(d,x,y,g->fg); else if (i>0) line(d,lx,ly,x,y,g->fg,g->lw);
                lx=x; ly=y; } }
        else if (op==66){ n=(len-12)/8; for (int i=0;i<n;i++) line(d,gs16(r,12+8*i),gs16(r,14+8*i),gs16(r,16+8*i),gs16(r,18+8*i),g->fg,g->lw); }
        else if (op==67||op==69){ n=(len-12)/8; for (int i=0;i<n;i++){ int x=gs16(r,12+8*i),y=gs16(r,14+8*i),rw=g16(r,16+8*i),rh=g16(r,18+8*i);
            if (op==69) fillr(d,x,y,rw,rh,g->fg); else rectr(d,x,y,rw+1,rh+1,g->fg); } }
        else if (op==68||op==71){ n=(len-12)/12; for (int i=0;i<n;i++) ellipse(d,gs16(r,12+12*i),gs16(r,14+12*i),g16(r,16+12*i),g16(r,18+12*i),g->fg,op==71); }
        else if (op==70){ int cnt=(len-16)/4; if (cnt>0&&cnt<=60){ int16_t pts[128]; int cx=0,cy=0;
            for (int i=0;i<cnt;i++){ int x=gs16(r,16+4*i), y=gs16(r,18+4*i); if (r[13]==1&&i>0){ x+=cx; y+=cy; } cx=x; cy=y; pts[2*i]=x; pts[2*i+1]=y; }
            polyfill(d,pts,cnt,g->fg); } }
        if (dw) damage_window(dw); break; }
    case 72: { d=drawable(g32(r,4),&dw); g=gfind(g32(r,8)); if(!d||!g) break;
        int iw=g16(r,12), ih=g16(r,14), dx=gs16(r,16), dy=gs16(r,18), depth=r[21]; const uint8_t *data=r+24;
        if (r[1]==2){ int stride=iw*4; for (int j=0;j<ih;j++) for (int i=0;i<iw;i++){ uint32_t v=g32(data,j*stride+i*4); put(d,dx+i,dy+j,v&0xFFFFFF); } }
        else if (r[1]==0 || depth==1){ int stride=((iw+31)/32)*4; for (int j=0;j<ih;j++) for (int i=0;i<iw;i++){ int bit=(data[j*stride+i/8]>>(i&7))&1; put(d,dx+i,dy+j,bit?g->fg:g->bg); } }
        if (dw) damage_window(dw); break; }
    case 73: { d=drawable(g32(r,4),NULL); if(!d){ send_error(c,9,g32(r,4),0,op,seq); break; }
        int x=gs16(r,8), y=gs16(r,10), iw=g16(r,12), ih=g16(r,14);
        reply_hdr(rep,24,seq,iw*ih); cq(c,rep,32);
        for (int j=0;j<ih;j++) for (int i=0;i<iw;i++){ uint32_t v=0; int sx=x+i, sy=y+j; if(sx>=0&&sx<d->w&&sy>=0&&sy<d->h) v=d->px[sy*d->w+sx]; uint8_t b[4]; put32(b,0,v); cq(c,b,4); }
        break; }
    case 74: { d=drawable(g32(r,4),&dw); g=gfind(g32(r,8)); if(!d||!g) break;
        int x=gs16(r,12), y=gs16(r,14); int o=16;
        while (o+2<=len){ int n=r[o]; if (n==255){ o+=5; continue; } if (n==0 && o+2>=len) break; x+=(int8_t)r[o+1]; if(o+2+n>len) break;
            text(d,x,y-12,r+o+2,n,g->fg,0,0); x+=n*8; o+=2+n; }
        if (dw) damage_window(dw); break; }
    case 76: case 77: { d=drawable(g32(r,4),&dw); g=gfind(g32(r,8)); if(!d||!g) break;
        int n=r[1], x=gs16(r,12), y=gs16(r,14);
        if (op==76) text(d,x,y-12,r+16,n,g->fg,1,g->bg);
        else for (int i=0;i<n;i++) glyph(d,x+i*8,y-12,r[16+2*i+1],g->fg,1,g->bg);
        if (dw) damage_window(dw); break; }
    case 78: case 79: break;
    case 84: reply_hdr(rep,0,seq,0); { int rr=g16(r,8)>>8, gg=g16(r,10)>>8, bb=g16(r,12)>>8;
        put16(rep,8,g16(r,8)); put16(rep,10,g16(r,10)); put16(rep,12,g16(r,12)); put32(rep,16,(rr<<16)|(gg<<8)|bb); } cq(c,rep,32); break;
    case 85: { int n=g16(r,8),ok; uint32_t col=named_color(r+12,n,&ok);
        if (!ok){ send_error(c,15,0,0,op,seq); break; }
        reply_hdr(rep,0,seq,0); put32(rep,8,col);
        put16(rep,12,((col>>16)&255)*257); put16(rep,14,((col>>8)&255)*257); put16(rep,16,(col&255)*257);
        put16(rep,18,((col>>16)&255)*257); put16(rep,20,((col>>8)&255)*257); put16(rep,22,(col&255)*257); cq(c,rep,32); break; }
    case 92: { int n=g16(r,8),ok; uint32_t col=named_color(r+12,n,&ok);
        if (!ok){ send_error(c,15,0,0,op,seq); break; }
        reply_hdr(rep,0,seq,0);
        put16(rep,8,((col>>16)&255)*257); put16(rep,10,((col>>8)&255)*257); put16(rep,12,(col&255)*257);
        put16(rep,14,((col>>16)&255)*257); put16(rep,16,((col>>8)&255)*257); put16(rep,18,(col&255)*257); cq(c,rep,32); break; }
    case 93: case 94: case 95: case 96: break;
    case 97: reply_hdr(rep,0,seq,0); put16(rep,8,g16(r,8)); put16(rep,10,g16(r,10)); cq(c,rep,32); break;
    case 98: reply_hdr(rep,0,seq,0); cq(c,rep,32); break;
    case 99: reply_hdr(rep,0,seq,0); cq(c,rep,32); break;
    case 101: { int first=r[4], cnt=r[5]; reply_hdr(rep,2,seq,cnt*2); cq(c,rep,32);
        for (int i=0;i<cnt;i++){ int kc=first+i, e=kc-8; uint8_t b[8]; put32(b,0,e>0?keysym(e,0):0); put32(b,4,e>0?keysym(e,1):0); cq(c,b,8); } break; }
    case 103: reply_hdr(rep,1,seq,5); cq(c,rep,32); { uint8_t z[20]={0}; cq(c,z,20); } break;
    case 106: reply_hdr(rep,0,seq,0); put16(rep,8,2); put16(rep,10,1); put16(rep,12,4); cq(c,rep,32); break;
    case 108: reply_hdr(rep,0,seq,0); cq(c,rep,32); break;
    case 117: reply_hdr(rep,5,seq,2); cq(c,rep,32); { uint8_t m[8]={1,2,3,4,5,0,0,0}; cq(c,m,8); } break;
    case 119: reply_hdr(rep,1,seq,2); cq(c,rep,32); { uint8_t m[8]={50,66,37,64,0,0,0,0}; cq(c,m,8); } break;
    case 25: case 22: case 24: case 19: case 41: case 57: case 58: case 59: case 100: case 102: case 104: case 105: case 107: case 109: case 113: case 115: case 127: case 21: case 26: case 27: case 28: case 29: case 30: case 31: break;
    default:
        send_error(c,1,0,0,op,seq); break;
    }
}

static void process_client(int c){
    struct client *k=&cl[c];
    if (!k->handshaken){
        if (k->inlen<12) return;
        int nl=g16(k->in,6), dl=g16(k->in,8);
        int total=12+((nl+3)&~3)+((dl+3)&~3);
        if (k->inlen<total) return;
        if (k->in[0]!='l'){ client_close(c); return; }
        static const char vendor[]="Nex Xnex";
        int vl=strlen(vendor), vp=(vl+3)&~3;
        int extra=8+4+4+4+4+vp+8+40+8+16+24;
        /* additional data size: header fields (32 bytes) + vendor + formats + screen(40) + depth(8) + visual(24) */
        extra=32+vp+8+40+8+24;
        uint8_t *b=calloc(1,8+extra); b[0]=1; put16(b,2,11); put16(b,4,0); put16(b,6,extra/4);
        uint8_t *a=b+8;
        put32(a,0,11000000); put32(a,4,k->base); put32(a,8,0x1FFFFF); put32(a,12,256); put16(a,16,vl); put16(a,18,0xFFFF);
        a[20]=1; a[21]=1; a[22]=0; a[23]=0; a[24]=32; a[25]=32; a[26]=8; a[27]=255;
        memcpy(a+32,vendor,vl);
        uint8_t *f=a+32+vp; f[0]=24; f[1]=32; f[2]=32;
        uint8_t *s=f+8;
        put32(s,0,ROOT); put32(s,4,0x21); put32(s,8,0xFFFFFF); put32(s,12,0); put32(s,16,0);
        put16(s,20,SW); put16(s,22,SH); put16(s,24,SW*254/960); put16(s,26,SH*254/960); put16(s,28,1); put16(s,30,1);
        put32(s,32,0x22); s[36]=0; s[37]=0; s[38]=24; s[39]=1;
        uint8_t *dp=s+40; dp[0]=24; put16(dp,2,1);
        uint8_t *v=dp+8; put32(v,0,0x22); v[4]=4; v[5]=8; put16(v,6,256); put32(v,8,0xFF0000); put32(v,12,0x00FF00); put32(v,16,0x0000FF);
        cq(c,b,8+extra); free(b);
        k->handshaken=1; memmove(k->in,k->in+total,k->inlen-total); k->inlen-=total;
    }
    while (k->used && k->inlen>=4){
        int len=g16(k->in,2)*4;
        if (len==0){ client_close(c); return; }
        if (k->inlen<len) break;
        k->seq=(k->seq+1)&0xFFFF;
        handle_request(c,k->in,len);
        if (!k->used) return;
        memmove(k->in,k->in+len,k->inlen-len); k->inlen-=len;
    }
}

/* ---------------- window manager interaction ---------------- */
static int dragging=-1, drag_dx, drag_dy;
static void close_window_request(struct window *w){
    if (w->wm_delete && w->client>=0){
        uint8_t ev[32]; memset(ev,0,32); ev[0]=33; ev[1]=32; put32(ev,4,w->id); put32(ev,8,A_WM_PROTOCOLS); put32(ev,12,A_WM_DELETE); put32(ev,16,0);
        send_event(w->client,ev);
    } else if (w->client>=0) client_close(w->client);
}
static void button_down(int b){
    if (b==1){
        if (menu_open){
            int mh=NMENU*24+8, my=SH-PANEL_H-mh;
            if (px>=4&&px<164&&py>=my+4&&py<my+4+NMENU*24){
                int i=(py-my-4)/24;
                if (menu_cmds[i]) start_program(menu_cmds[i]); else running=0;
            }
            menu_open=0; damage(0,0,SW,SH); return;
        }
        if (py>=SH-PANEL_H){
            if (px>=4&&px<74){ menu_open=1; damage(0,0,SW,SH); return; }
            for (int zi=0,kk=0;zi<nz;zi++){ struct window *w=&win[zorder[zi]]; if (w->override) continue;
                int tx,tw; panel_task_rect(kk++,&tx,&tw);
                if (px>=tx&&px<tx+tw){ raise_top(zorder[zi]); set_focus(zorder[zi]); damage(0,0,SW,SH); return; } }
            return;
        }
    }
    int ti=top_at(px,py);
    if (ti<0) return;
    struct window *t=&win[ti];
    if (!t->override && ti!=focus_w){ raise_top(ti); set_focus(ti); damage(0,0,SW,SH); }
    int fx,fy,fw,fh; frame_rect(t,&fx,&fy,&fw,&fh);
    if (!t->override && py<fy+TITLE_H+BORDER){
        if (b==1){
            if (px>=fx+fw-TITLE_H-1 && px<fx+fw-3){ close_window_request(t); return; }
            dragging=ti; drag_dx=px-t->x; drag_dy=py-t->y;
        }
        return;
    }
    pointer_event(4,b);
}
static void handle_input(void){
    struct input_event ev[32]; int n=read(ev_fd,ev,sizeof ev);
    if (n<=0) return;
    for (int i=0;i<n/(int)sizeof(struct input_event);i++){
        struct input_event *e=&ev[i];
        if (e->type==2){
            int ox=px, oy=py;
            if (e->code==0) px+=e->value; else py+=e->value;
            if (px<0) px=0; if (px>=SW) px=SW-1; if (py<0) py=0; if (py>=SH) py=SH-1;
            damage(ox,oy,14,20); damage(px,py,14,20);
            if (dragging>=0){
                struct window *t=&win[dragging];
                if (t->id){ damage_window(t); t->x=px-drag_dx; t->y=py-drag_dy; if (t->y<TITLE_H+BORDER) t->y=TITLE_H+BORDER; damage_window(t); }
            } else if (menu_open) damage(0,SH-PANEL_H-NMENU*24-8,170,NMENU*24+8);
            else pointer_event(6,0);
        } else if (e->type==1){
            if (e->code>=0x110 && e->code<=0x112){
                int b=e->code-0x110+1; int bit=1<<(b-1);
                if (e->value){ btns|=bit; button_down(b); }
                else { btns&=~bit; if (dragging>=0){ dragging=-1; } else pointer_event(5,b); }
            } else {
                int code=e->code;
                if (code==42||code==54) mod_shift=e->value?(mod_shift|(code==42?1:2)):(mod_shift&~(code==42?1:2));
                if (code==29||code==97) mod_ctrl=e->value?(mod_ctrl|(code==29?1:2)):(mod_ctrl&~(code==29?1:2));
                if (code==56||code==100) mod_alt=e->value?(mod_alt|(code==56?1:2)):(mod_alt&~(code==56?1:2));
                if (code==58 && e->value) caps=!caps;
                modmask=(mod_shift?1:0)|(caps?2:0)|(mod_ctrl?4:0)|(mod_alt?8:0);
                if (code==14 && mod_ctrl && mod_alt && e->value){ running=0; return; }
                key_event(e->value?2:3,code+8);
            }
        }
    }
}

static void reap(void){ int st; while (waitpid_nb(-1,&st)>0); }

int main(int argc, char **argv){
    /* framebuffer + input */
    fbmem=(uint32_t*)fb_map(&fbi);
    if (!fbmem || (uint32_t)fbmem>=0xFFFFF000u){ printf("Xnex: no framebuffer available\n"); return 1; }
    ev_fd=open("/dev/events",O_RDONLY);
    if (ev_fd<0){ printf("Xnex: cannot open /dev/events\n"); return 1; }
    ioctl(ev_fd,0x4501,0);
    scr.w=SW; scr.h=SH; scr.px=malloc(SW*SH*4);
    if (!scr.px){ printf("Xnex: out of memory\n"); return 1; }
    for (int i=0;i<SW*SH;i++) scr.px[i]=0;
    unlink("/tmp/.X11-unix/X0");
    listen_fd=usocket();
    if (ubind(listen_fd,"/tmp/.X11-unix/X0")<0 || ulisten(listen_fd)<0){ printf("Xnex: cannot create socket\n"); return 1; }
    ioctl(0,0x7010,1);                       /* console -> graphics mode */
    damage(0,0,SW,SH); compose();
    int autostart = argc<2 || strcmp(argv[1],"-noterm");
    if (autostart) start_program("/bin/xterm");
    struct pollfd pf[2+MAXC];
    int lastsec=-1;
    while (running){
        int n=0, map[2+MAXC];
        pf[n].fd=ev_fd; pf[n].events=POLLIN; map[n++]=-1;
        pf[n].fd=listen_fd; pf[n].events=POLLIN; map[n++]=-2;
        for (int i=0;i<MAXC;i++) if (cl[i].used){ pf[n].fd=cl[i].fd; pf[n].events=POLLIN; map[n++]=i; }
        poll(pf,n,200);
        for (int i=0;i<n;i++){
            if (!(pf[i].revents&(POLLIN|POLLHUP))) continue;
            if (map[i]==-1) handle_input();
            else if (map[i]==-2){
                int fd=uaccept(listen_fd); if (fd<0) continue;
                int slot=-1; for (int j=0;j<MAXC;j++) if (!cl[j].used){ slot=j; break; }
                if (slot<0){ close(fd); continue; }
                memset(&cl[slot],0,sizeof cl[slot]); cl[slot].used=1; cl[slot].fd=fd; cl[slot].base=(uint32_t)(slot+1)<<21;
                set_nonblock(fd);
            } else {
                int c=map[i]; struct client *k=&cl[c];
                int r=read(k->fd,k->in+k->inlen,sizeof k->in-k->inlen);
                if (r==0){ client_close(c); continue; }
                if (r>0){ k->inlen+=r; process_client(c); }
            }
        }
        for (int i=0;i<MAXC;i++) if (cl[i].used) cflush(i);
        int sec=time(); if (sec!=lastsec){ lastsec=sec; damage(SW-90,SH-PANEL_H,90,PANEL_H); }
        reap();
        compose();
    }
    for (int i=0;i<MAXC;i++) if (cl[i].used) client_close(i);
    unlink("/tmp/.X11-unix/X0");
    ioctl(0,0x7010,0);
    printf("Xnex: server stopped\n");
    return 0;
}
