#include "xlib.h"

#define COLS 80
#define ROWS 28
static uint16_t cell[ROWS][COLS];
static int cx, cy, dirty[ROWS], attr=0x07, esc, escn, escp[4], rtop=0, rbot=ROWS-1, scx, scy, escpriv;
static uint32_t win, gc;
static const uint32_t pal[16]={0x12151A,0xE06C75,0x98C379,0xE5C07B,0x61AFEF,0xC678DD,0x56B6C2,0xC7D0DA,
                               0x5A6472,0xFF7B86,0xB2E08A,0xFFD68A,0x7CC0FF,0xE29BF0,0x7ADBE6,0xF2F6FA};
static int shell_pid, to_sh, from_sh;
static char inb[256]; static int inl;

static void clear_row(int y){ for (int x=0;x<COLS;x++) cell[y][x]=(attr<<8)|' '; dirty[y]=1; }
static void scroll_up(int n){
    int h=rbot-rtop+1; if (n>h) n=h; if (n<1) return;
    memmove(cell[rtop],cell[rtop+n],sizeof cell[0]*(h-n));
    for (int y=rbot-n+1;y<=rbot;y++) clear_row(y);
    for (int y=rtop;y<=rbot;y++) dirty[y]=1;
}
static void scroll_down(int n){
    int h=rbot-rtop+1; if (n>h) n=h; if (n<1) return;
    memmove(cell[rtop+n],cell[rtop],sizeof cell[0]*(h-n));
    for (int y=rtop;y<rtop+n;y++) clear_row(y);
    for (int y=rtop;y<=rbot;y++) dirty[y]=1;
}
static void lf(void){ if (cy==rbot) scroll_up(1); else if (cy<ROWS-1) cy++; }
static void nl(void){ cx=0; lf(); }
static void csi(char c){
    int a=escp[0], b=escp[1];
    switch(c){
    case 'm': for (int i=0;i<=escn&&i<4;i++){ int v=escp[i];
        if(v==0) attr=0x07; else if(v==1) attr|=0x08; else if(v==7) attr=(attr>>4)|(attr<<4);
        else if(v>=30&&v<=37) attr=(attr&0xF8)|(v-30)|(attr&8); else if(v>=40&&v<=47) attr=(attr&0x0F)|((v-40)<<4);
        else if(v>=90&&v<=97) attr=(attr&0xF0)|(v-90+8); } break;
    case 'H': case 'f': dirty[cy]=1; cy=(a?a:1)-1; cx=(b?b:1)-1; if(cy>=ROWS) cy=ROWS-1; if(cx>=COLS) cx=COLS-1; break;
    case 'A': cy-=a?a:1; if(cy<0) cy=0; break;
    case 'B': cy+=a?a:1; if(cy>=ROWS) cy=ROWS-1; break;
    case 'C': cx+=a?a:1; if(cx>=COLS) cx=COLS-1; break;
    case 'D': cx-=a?a:1; if(cx<0) cx=0; break;
    case 'J': if (a==2||a==3){ for(int y=0;y<ROWS;y++) clear_row(y); }
              else if (a==1){ for(int y=0;y<cy;y++) clear_row(y); for(int x=0;x<=cx&&x<COLS;x++) cell[cy][x]=(attr<<8)|' '; dirty[cy]=1; }
              else { for(int x=cx;x<COLS;x++) cell[cy][x]=(attr<<8)|' '; dirty[cy]=1; for(int y=cy+1;y<ROWS;y++) clear_row(y); } break;
    case 'K': if (a==2){ clear_row(cy); } else if (a==1){ for(int x=0;x<=cx&&x<COLS;x++) cell[cy][x]=(attr<<8)|' '; dirty[cy]=1; }
              else { for(int x=cx;x<COLS;x++) cell[cy][x]=(attr<<8)|' '; dirty[cy]=1; } break;
    case 'G': cx=(a?a:1)-1; if(cx>=COLS) cx=COLS-1; break;
    case 'd': cy=(a?a:1)-1; if(cy>=ROWS) cy=ROWS-1; break;
    case 'E': cy+=a?a:1; if(cy>=ROWS) cy=ROWS-1; cx=0; break;
    case 'F': cy-=a?a:1; if(cy<0) cy=0; cx=0; break;
    case 'X': { int n=a?a:1; for(int x=cx;x<cx+n&&x<COLS;x++) cell[cy][x]=(attr<<8)|' '; dirty[cy]=1; break; }
    case 'P': { int n=a?a:1; if (n>COLS-cx) n=COLS-cx; memmove(&cell[cy][cx],&cell[cy][cx+n],sizeof(uint16_t)*(COLS-cx-n)); for(int x=COLS-n;x<COLS;x++) cell[cy][x]=(attr<<8)|' '; dirty[cy]=1; break; }
    case '@': { int n=a?a:1; if (n>COLS-cx) n=COLS-cx; memmove(&cell[cy][cx+n],&cell[cy][cx],sizeof(uint16_t)*(COLS-cx-n)); for(int x=cx;x<cx+n;x++) cell[cy][x]=(attr<<8)|' '; dirty[cy]=1; break; }
    case 'L': if (cy>=rtop&&cy<=rbot){ int st=rtop; rtop=cy; scroll_down(a?a:1); rtop=st; } break;
    case 'M': if (cy>=rtop&&cy<=rbot){ int st=rtop; rtop=cy; scroll_up(a?a:1); rtop=st; } break;
    case 'S': scroll_up(a?a:1); break;
    case 'T': scroll_down(a?a:1); break;
    case 'r': { int t=(a?a:1)-1, bt=(b?b:ROWS)-1; if (bt>=ROWS) bt=ROWS-1; if (t<bt){ rtop=t; rbot=bt; } cx=0; cy=0; break; }
    case 's': scx=cx; scy=cy; break;
    case 'u': cx=scx; cy=scy; break;
    }
}
static void putc_term(unsigned char c){
    dirty[cy]=1;
    if (esc==1){
        if(c=='['){ esc=2; escn=0; escpriv=0; escp[0]=escp[1]=escp[2]=escp[3]=0; }
        else if(c==']'){ esc=4; }
        else if(c=='('||c==')'){ esc=3; }
        else if(c=='7'){ scx=cx; scy=cy; esc=0; }
        else if(c=='8'){ cx=scx; cy=scy; esc=0; }
        else if(c=='M'){ if (cy==rtop) scroll_down(1); else if (cy>0) cy--; esc=0; }
        else if(c=='c'){ for(int y=0;y<ROWS;y++) clear_row(y); cx=cy=0; rtop=0; rbot=ROWS-1; attr=0x07; esc=0; }
        else esc=0;
        return; }
    if (esc==3){ esc=0; return; }
    if (esc==4){ if (c==7||c=='\\') esc=0; return; }
    if (esc==2){ if(c>='0'&&c<='9') escp[escn]=escp[escn]*10+c-'0'; else if(c==';'){ if(escn<3) escn++; } else if(c=='?'||c=='>'||c=='=') escpriv=1; else if(c>=0x20&&c<=0x2F){} else { if(!escpriv) csi(c); esc=0; } return; }
    switch(c){
    case 27: esc=1; break;
    case '\n': nl(); break;
    case '\r': cx=0; break;
    case '\b': if(cx>0) cx--; break;
    case '\t': cx=(cx+8)&~7; if(cx>=COLS) nl(); break;
    default: if(c<32) break; if(cx>=COLS) nl(); cell[cy][cx++]=(attr<<8)|c; dirty[cy]=1;
    }
}
static void render(void){
    char row[COLS+1];
    for (int y=0;y<ROWS;y++){
        if (!dirty[y]) continue; dirty[y]=0;
        int x=0;
        while (x<COLS){
            int a=cell[y][x]>>8, s=x;
            int cur=(y==cy && x==cx);
            if (cur){ a=((a>>4)|(a<<4))&0xFF; row[0]=cell[y][x]&0xFF; if(!row[0]) row[0]=' '; xset_colors(gc,pal[a>>4],pal[a>>4]); xfill_rect(win,gc,x*8+4,y*16+4,8,16); xset_colors(gc,pal[a&15],pal[a>>4]); xtext(win,gc,x*8+4,y*16+12+4,row,1); x++; continue; }
            int n=0;
            while (x<COLS && (cell[y][x]>>8)==a && !(y==cy&&x==cx)){ char ch=cell[y][x]&0xFF; row[n++]=ch?ch:' '; x++; }
            xset_colors(gc,pal[a>>4],pal[a>>4]); xfill_rect(win,gc,s*8+4,y*16+4,n*8,16); xset_colors(gc,pal[a&15],pal[a>>4]); xtext(win,gc,s*8+4,y*16+12+4,row,n);
        }
    }
    dirty[cy]=1;   /* cursor row is redrawn every frame */
}
static void send_sh(const char *s,int n){ if (to_sh>=0) write(to_sh,s,n); }
static void key(uint8_t *ev){
    int state=ev[28]|(ev[29]<<8); uint32_t ks=xkeysym(ev[1],state);
    const char *seq=0;
    switch (ks){
    case 0xFF0D: case 0xFF8D: seq="\r"; break;
    case 0xFF08: seq="\x7f"; break;
    case 0xFF09: seq="\t"; break;
    case 0xFF1B: seq="\x1b"; break;
    case 0xFF51: seq="\x1b[D"; break; case 0xFF52: seq="\x1b[A"; break; case 0xFF53: seq="\x1b[C"; break; case 0xFF54: seq="\x1b[B"; break;
    case 0xFF50: seq="\x1b[H"; break; case 0xFF57: seq="\x1b[F"; break; case 0xFFFF: seq="\x1b[3~"; break;
    case 0xFF55: seq="\x1b[5~"; break; case 0xFF56: seq="\x1b[6~"; break; case 0xFF63: seq="\x1b[2~"; break;
    }
    if (seq){ send_sh(seq,strlen(seq)); return; }
    if ((state&4) && ks>='a'&&ks<='z'){ char c=(char)(ks-'a'+1); send_sh(&c,1); return; }      /* Ctrl+letter -> control character (^C is turned into SIGINT by the pty) */
    if ((state&4) && ks>='A'&&ks<='Z'){ char c=(char)(ks-'A'+1); send_sh(&c,1); return; }
    if (ks>=32 && ks<127){ char c=(char)ks; send_sh(&c,1); }
}
int main(int argc,char **argv){
    char *cav[16]; int cac=0;
    for (int i=1;i<argc;i++) if (!strcmp(argv[i],"-version")||!strcmp(argv[i],"--version")||!strcmp(argv[i],"-v")){ puts("XTerm(388)"); return 0; }
    for (int i=1;i<argc;i++) if (!strcmp(argv[i],"-e")){ for (int j=i+1;j<argc && cac<15;j++) cav[cac++]=argv[j]; break; }
    cav[cac]=0;
    if (xopen()<0){ fprintf(2,"xterm: cannot connect to X server\n"); return 1; }
    for (int y=0;y<ROWS;y++) clear_row(y);
    win=xcreate_window(X.root,60,60,COLS*8+8,ROWS*16+8,0x12151A,KeyPressMask|ExposureMask|StructureNotifyMask);
    xset_title(win,"Terminal"); xset_delete_protocol(win);
    gc=xcreate_gc(win,0xC7D0DA,0x12151A); xset_font(gc,"8x13"); xmap(win);
    int m=open("/dev/ptmx",2);                                  /* O_RDWR */
    if (m<0){ fprintf(2,"xterm: cannot open /dev/ptmx\n"); return 1; }
    int zero=0, ptn=0; ioctl(m,0x40045431,(int)&zero); ioctl(m,0x80045430,(int)&ptn);   /* TIOCSPTLCK, TIOCGPTN */
    uint16_t ws[4]={ROWS,COLS,0,0}; ioctl(m,0x5414,(int)ws);
    char spath[24]; snprintf(spath,sizeof spath,"/dev/pts/%d",ptn);
    shell_pid=fork();
    if (shell_pid==0){
        setsid(); int s=open(spath,2); if (s<0) exit(1);
        ioctl(s,0x540E,0);                                      /* TIOCSCTTY */
        dup2(s,0); dup2(s,1); dup2(s,2); for (int i=3;i<32;i++) close(i);
        char *a[]={"/bin/sh","-i",NULL};
        char *e[]={"TERM=linux","HOME=/root","USER=root","PATH=/usr/bin:/bin:/usr/sbin:/sbin","SHELL=/bin/sh","COLUMNS=80","LINES=28","DISPLAY=:0","XDG_RUNTIME_DIR=/tmp","XTERM_VERSION=XTerm(388)","XLOCALEDIR=/usr/share/X11/locale","XFILESEARCHPATH=/usr/share/X11/app-defaults/%N%C:/usr/share/X11/app-defaults/%N","ENV=/root/.mkshrc",NULL};
        if (cac){ execve_env(cav[0],cav,e); exit(1); }
        execve_env("/bin/sh",a,e); exit(1);
    }
    to_sh=m; from_sh=m;
    for (;;){
        render(); xflush();
        struct pollfd pf[2]={{X.fd,POLLIN,0},{from_sh,POLLIN,0}};
        poll(pf,2,500);
        if (pf[1].revents&(POLLIN|POLLHUP)){
            char b[512]; int n=read(from_sh,b,sizeof b);
            if (n<=0) break;
            for (int i=0;i<n;i++) putc_term(b[i]);
        }
        while (poll(&(struct pollfd){X.fd,POLLIN,0},1,0)>0){
            uint8_t ev[32]; int r=xnext_event(ev,0); if (r<=0) goto done;
            int t=ev[0]&0x7F;
            if (t==2) key(ev);
            else if (t==12) for (int y=0;y<ROWS;y++) dirty[y]=1;
            else if (t==33) goto done;
        }
    }
done:
    kill(shell_pid); close(X.fd);
    return 0;
}
