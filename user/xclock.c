#include "xlib.h"

static const int tab[16]={0,105,208,309,407,500,588,669,743,809,866,914,951,978,995,1000};
static int s0(int i){ i=((i%60)+60)%60; int q=i/15, r=i%15; switch(q){ case 0: return tab[r]; case 1: return tab[15-r]; case 2: return -tab[r]; default: return -tab[15-r]; } }
static int cs(int i){ return s0(i); }
static int sn(int i){ return s0(i+15); }

int main(void){
    if (xopen()<0){ fprintf(2,"xclock: cannot connect to X server\n"); return 1; }
    uint32_t w=xcreate_window(X.root,700,90,240,270,0xF4F1E8,ExposureMask|StructureNotifyMask);
    xset_title(w,"Clock"); xset_delete_protocol(w);
    uint32_t gc=xcreate_gc(w,0x202830,0xF4F1E8); xmap(w);
    int CX=120, CY=120, R=100;
    for (;;){
        int t=time()%86400, h=t/3600%12, m=t/60%60, s=t%60;
        xclear(w);
        xset_colors(gc,0x1B2A41,0xF4F1E8); xset_linewidth(gc,3); xarc(w,gc,CX-R,CY-R,2*R,2*R,0);
        for (int i=0;i<60;i++){
            int r1=(i%5==0)?R-14:R-6;
            xset_linewidth(gc,i%5==0?3:1);
            xline(w,gc,CX+cs(i)*r1/1000,CY-sn(i)*r1/1000,CX+cs(i)*(R-2)/1000,CY-sn(i)*(R-2)/1000);
        }
        int ha=h*5+m/12;
        xset_linewidth(gc,6); xline(w,gc,CX,CY,CX+cs(ha)*55/1000,CY-sn(ha)*55/1000);
        xset_linewidth(gc,4); xline(w,gc,CX,CY,CX+cs(m)*80/1000,CY-sn(m)*80/1000);
        xset_colors(gc,0xC0392B,0xF4F1E8); xset_linewidth(gc,2); xline(w,gc,CX-cs(s)*15/1000,CY+sn(s)*15/1000,CX+cs(s)*90/1000,CY-sn(s)*90/1000);
        xset_colors(gc,0x1B2A41,0xF4F1E8); xarc(w,gc,CX-5,CY-5,10,10,1);
        char b[16]; snprintf(b,16,"%02d:%02d:%02d UTC",t/3600,m,s); xtext(w,gc,120-6*8,258,b,strlen(b));
        uint8_t ev[32]; int r=xnext_event(ev,1000);
        if (r<0) break;
        if (r==1 && (ev[0]&0x7F)==33) break;
    }
    return 0;
}
