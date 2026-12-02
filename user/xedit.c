#include "xlib.h"

#define COLS 80
#define ROWS 27
#define MAXBUF 32768
static char buf[MAXBUF]; static int len, cur, top, modified;
static const char *path="/root/untitled.txt";
static char status[96];

static int line_start(int p){ while(p>0 && buf[p-1]!='\n') p--; return p; }
static int line_end(int p){ while(p<len && buf[p]!='\n') p++; return p; }
static void insert(char c){ if(len>=MAXBUF-1) return; memmove(buf+cur+1,buf+cur,len-cur); buf[cur++]=c; len++; modified=1; }
static void del(int p){ if(p<0||p>=len) return; memmove(buf+p,buf+p+1,len-p-1); len--; modified=1; }
static void save(void){
    int fd=open(path,O_WRONLY|O_CREAT|O_TRUNC); if(fd<0){ snprintf(status,96," cannot save %s",path); return; }
    write(fd,buf,len); close(fd); modified=0; snprintf(status,96," saved %s (%d bytes)",path,len);
}
static void draw(uint32_t w,uint32_t gc){
    int line=0, p=0, curline=0, curcol=0;
    for (int i=0;i<cur;i++){ if(buf[i]=='\n'){ curline++; } }
    curcol=cur-line_start(cur);
    if (curline<top) top=curline; if (curline>=top+ROWS) top=curline-ROWS+1;
    xset_colors(gc,0xE6E6E6,0x1E1F22);
    char row[COLS+1];
    for (int y=0;y<ROWS;y++){
        int ln=top+y;
        /* find line ln */
        line=0; p=0; while(line<ln && p<=len){ int e=line_end(p); if(e>=len){ p=len+1; break; } p=e+1; line++; }
        memset(row,' ',COLS);
        if (p<=len){ int e=line_end(p); int n=e-p; if(n>COLS) n=COLS; for(int i=0;i<n;i++) row[i]=buf[p+i]>=32?buf[p+i]:' '; }
        if (ln==curline && curcol<COLS){ xtext(w,gc,4,y*16+16,row,COLS); xset_colors(gc,0x1E1F22,0xE6E6E6); xtext(w,gc,4+curcol*8,y*16+16,&row[curcol],1); xset_colors(gc,0xE6E6E6,0x1E1F22); }
        else xtext(w,gc,4,y*16+16,row,COLS);
    }
    char st[COLS+1]; memset(st,' ',COLS);
    int n=snprintf(st,COLS,"%s %s  Ln %d Col %d | ^S save  ^Q quit%s",path,modified?"[+]":"",curline+1,curcol+1,status);
    st[n<COLS?n:COLS-1]=' ';
    xset_colors(gc,0x000000,0x8FB8DE); xtext(w,gc,4,ROWS*16+16,st,COLS);
}
int main(int argc,char **argv){
    if (argc>1) path=argv[1];
    int fd=open(path,O_RDONLY); if(fd>=0){ len=read(fd,buf,MAXBUF-1); if(len<0) len=0; close(fd); }
    if (xopen()<0){ fprintf(2,"xedit: cannot connect to X server\n"); return 1; }
    uint32_t w=xcreate_window(X.root,120,100,COLS*8+8,(ROWS+1)*16+8,0x1E1F22,KeyPressMask|ExposureMask|StructureNotifyMask);
    xset_title(w,"Editor"); xset_delete_protocol(w);
    uint32_t gc=xcreate_gc(w,0xE6E6E6,0x1E1F22); xmap(w);
    for (;;){
        draw(w,gc);
        uint8_t ev[32]; int r=xnext_event(ev,-1); if(r<=0) break;
        int t=ev[0]&0x7F;
        if (t==33) break;
        if (t!=2) continue;
        status[0]=0;
        int state=ev[28]|(ev[29]<<8); uint32_t ks=xkeysym(ev[1],state);
        if (state&4){ if(ks=='s') save(); else if(ks=='q') break; continue; }
        switch(ks){
        case 0xFF0D: case 0xFF8D: insert('\n'); break;
        case 0xFF08: if(cur>0){ cur--; del(cur); } break;
        case 0xFFFF: del(cur); break;
        case 0xFF51: if(cur>0) cur--; break;
        case 0xFF53: if(cur<len) cur++; break;
        case 0xFF50: cur=line_start(cur); break;
        case 0xFF57: cur=line_end(cur); break;
        case 0xFF52: { int ls=line_start(cur), col=cur-ls; if(ls>0){ int ps=line_start(ls-1); int pl=ls-1-ps; cur=ps+(col<pl?col:pl); } break; }
        case 0xFF54: { int ls=line_start(cur), col=cur-ls, le=line_end(cur); if(le<len){ int ns=le+1, ne=line_end(ns); int nl=ne-ns; cur=ns+(col<nl?col:nl); } break; }
        case 0xFF09: for(int i=0;i<4;i++) insert(' '); break;
        default: if(ks>=32&&ks<127) insert((char)ks);
        }
    }
    return 0;
}
