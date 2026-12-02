/* xeyes for Nex: two eyes whose pupils follow the mouse pointer (own tiny X client on top of xlib.h; talks plain X11 core protocol,
   so it runs on Xnex and on the real X.Org server Xfbdev). */
#include "xlib.h"

static long lsqrt(long v){ long lo=0, hi=1L<<16; while (lo<hi){ long m=(lo+hi+1)/2; if (m*m<=v) lo=m; else hi=m-1; } return lo; }
static int rd_reply32(uint8_t *r){ return xread_exact(r,32); }

/* QueryPointer on the root window -> root_x, root_y */
static int query_pointer(int *px,int *py){
    uint8_t *p=xalloc(38,0,8); xp32(p,4,X.root); xflush();
    uint8_t r[32];
    for (;;){
        if (rd_reply32(r)<0) return -1;
        if (r[0]==1) break;                    /* reply; anything else is an event/error (ignored) */
        if (r[0]==0) return -1;
    }
    *px=(int16_t)xg16(r,16); *py=(int16_t)xg16(r,18);
    return 0;
}
/* TranslateCoordinates window(0,0) -> root: where is our window on the screen? */
static int win_origin(uint32_t w,int *ox,int *oy){
    uint8_t *p=xalloc(40,0,16); xp32(p,4,w); xp32(p,8,X.root); xp16(p,12,0); xp16(p,14,0); xflush();
    uint8_t r[32];
    for (;;){
        if (rd_reply32(r)<0) return -1;
        if (r[0]==1) break;
        if (r[0]==0) return -1;
    }
    *ox=(int16_t)xg16(r,12); *oy=(int16_t)xg16(r,14);
    return 0;
}

int main(void){
    if (xopen()<0){ fprintf(2,"xeyes: cannot connect to X server\n"); return 1; }
    const int W=320, H=200;
    uint32_t w=xcreate_window(X.root,300,200,W,H,0xFFFFFF,ExposureMask|StructureNotifyMask|KeyPressMask);
    xset_title(w,"xeyes"); xset_delete_protocol(w);
    uint32_t gc=xcreate_gc(w,0x000000,0xFFFFFF); xmap(w);
    const int rx=68, ry=88, pr=18;                      /* eye radii, pupil radius */
    const int cxs[2]={W/4+5, 3*W/4-5}, cy=H/2;
    int lastx=-9999, lasty=-9999, ox=0, oy=0, first=1, tick=0;
    for (;;){
        int mx=0,my=0;
        if (query_pointer(&mx,&my)<0) break;
        if (first || mx!=lastx || my!=lasty || (++tick%20)==0){
            win_origin(w,&ox,&oy);
            lastx=mx; lasty=my; first=0;
            xclear(w);
            for (int i=0;i<2;i++){
                int ex=cxs[i], ey=cy;
                xset_colors(gc,0x000000,0xFFFFFF); xset_linewidth(gc,4);
                xarc(w,gc,ex-rx,ey-ry,2*rx,2*ry,0);
                /* pupil: towards the pointer, kept inside the eye (ellipse with radii reduced by the pupil radius) */
                int dx=(mx-ox)-ex, dy=(my-oy)-ey;
                int a=rx-pr-6, b=ry-pr-6;
                long nx=(long)dx*1024/a, ny=(long)dy*1024/b;        /* position in units of the inner ellipse */
                long n2=nx*nx+ny*ny;
                if (n2>1024L*1024L){ long n=lsqrt(n2); if (n<1) n=1; nx=nx*1024/n; ny=ny*1024/n; }
                int px=ex+(int)(nx*a/1024), py=ey+(int)(ny*b/1024);
                xset_colors(gc,0x000000,0xFFFFFF);
                xarc(w,gc,px-pr,py-pr,2*pr,2*pr,1);
                xset_colors(gc,0xFFFFFF,0xFFFFFF);
                xarc(w,gc,px-pr/3-4,py-pr/3-5,pr/2,pr/2,1);        /* highlight */
            }
            xflush();
        }
        uint8_t ev[32]; int r=xnext_event(ev,30);
        if (r<0) break;
        if (r==1){ int t=ev[0]&0x7F; if (t==33) break; if (t==2) break; }   /* ClientMessage (WM_DELETE) or KeyPress: quit */
    }
    return 0;
}
