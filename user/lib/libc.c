#include "nx.h"

size_t strlen(const char *s){ size_t n=0; while(s[n]) n++; return n; }
int strcmp(const char *a, const char *b){ while(*a&&*a==*b){a++;b++;} return (uint8_t)*a-(uint8_t)*b; }
int strncmp(const char *a, const char *b, size_t n){ while(n&&*a&&*a==*b){a++;b++;n--;} return n?(uint8_t)*a-(uint8_t)*b:0; }
char *strcpy(char *d, const char *s){ char *r=d; while((*d++=*s++)); return r; }
char *strncpy(char *d, const char *s, size_t n){ size_t i=0; for(;i<n&&s[i];i++) d[i]=s[i]; for(;i<n;i++) d[i]=0; return d; }
char *strcat(char *d, const char *s){ strcpy(d+strlen(d),s); return d; }
char *strchr(const char *s, int c){ for(;*s;s++) if(*s==(char)c) return (char*)s; return c?NULL:(char*)s; }
char *strrchr(const char *s, int c){ const char *r=NULL; for(;*s;s++) if(*s==(char)c) r=s; return (char*)r; }
char *strstr(const char *h, const char *n){ size_t l=strlen(n); if(!l) return (char*)h; for(;*h;h++) if(!strncmp(h,n,l)) return (char*)h; return NULL; }
void *memcpy(void *d, const void *s, size_t n){ void *r=d; asm volatile("rep movsb":"+D"(d),"+S"(s),"+c"(n)::"memory"); return r; }
void *memset(void *d, int c, size_t n){ void *r=d; asm volatile("rep stosb":"+D"(d),"+c"(n):"a"(c):"memory"); return r; }
void *memmove(void *d, const void *s, size_t n){
    if (d<=s||(uint8_t*)d>=(uint8_t*)s+n) return memcpy(d,s,n);
    uint8_t *dd=(uint8_t*)d+n; const uint8_t *ss=(const uint8_t*)s+n; while(n--) *--dd=*--ss; return d;
}
int memcmp(const void *a, const void *b, size_t n){ const uint8_t *x=a,*y=b; for(size_t i=0;i<n;i++) if(x[i]!=y[i]) return x[i]-y[i]; return 0; }
int atoi(const char *s){ int n=0,neg=0; while(isspace(*s)) s++; if(*s=='-'){neg=1;s++;} while(isdigit(*s)) n=n*10+(*s++-'0'); return neg?-n:n; }

/* ---- malloc: first fit on brk heap ---- */
struct mb { uint32_t size, used; };
static uint8_t *hbeg, *hend;
static void *grow(size_t need){
    if (!hbeg){ hbeg=hend=sbrk_raw(0); }
    size_t chunk=(need+sizeof(struct mb)+0xFFFF)&~0xFFFFu;
    uint8_t *want=hend+chunk;
    uint8_t *got=sbrk_raw((uint32_t)want);
    if (got<want) return NULL;
    struct mb *b=(struct mb*)hend; b->size=chunk-sizeof *b; b->used=0; hend=want; return b;
}
void *malloc(size_t n){
    n=(n+15)&~15u; if(!n) n=16;
    if (!hbeg && !grow(n)) return NULL;
    for (int pass=0;pass<2;pass++){
        for (uint8_t *p=hbeg;p<hend;){
            struct mb *b=(struct mb*)p;
            if (!b->used && b->size>=n){
                if (b->size>=n+sizeof *b+16){ struct mb *nb=(struct mb*)(p+sizeof *b+n); nb->size=b->size-n-sizeof *b; nb->used=0; b->size=n; }
                b->used=1; return p+sizeof *b;
            }
            p+=sizeof *b+b->size;
        }
        if (!grow(n)) return NULL;
    }
    return NULL;
}
void free(void *ptr){
    if(!ptr) return;
    ((struct mb*)((uint8_t*)ptr-sizeof(struct mb)))->used=0;
    for (uint8_t *p=hbeg;p<hend;){
        struct mb *c=(struct mb*)p; uint8_t *np=p+sizeof *c+c->size;
        if (!c->used && np<hend && !((struct mb*)np)->used){ c->size+=sizeof(struct mb)+((struct mb*)np)->size; continue; }
        p=np;
    }
}
void *calloc(size_t n, size_t m){ void *p=malloc(n*m); if(p) memset(p,0,n*m); return p; }
void *realloc(void *p, size_t n){
    if(!p) return malloc(n);
    struct mb *b=(struct mb*)((uint8_t*)p-sizeof *b);
    if (b->size>=n) return p;
    void *q=malloc(n); if(!q) return NULL; memcpy(q,p,b->size); free(p); return q;
}

/* ---- printf ---- */
static int pnum(char *o,int pos,int n,uint32_t v,int base,int width,int zero,int neg,int left){
    char t[16]; int l=0; const char *dg="0123456789abcdef";
    if(!v) t[l++]='0'; while(v){ t[l++]=dg[v%base]; v/=base; }
    int tot=l+neg, pad=width>tot?width-tot:0;
    #define P(c) do{ if(pos<n-1) o[pos]=(c); pos++; }while(0)
    if(!left&&!zero) while(pad--) P(' ');
    if(neg) P('-');
    if(!left&&zero) while(pad--) P('0');
    while(l) P(t[--l]);
    if(left) while(pad--) P(' ');
    return pos;
}
int vsnprintf(char *buf, size_t n, const char *fmt, va_list ap){
    int pos=0;
    #define PC(c) do{ if(pos<(int)n-1) buf[pos]=(c); pos++; }while(0)
    for (;*fmt;fmt++){
        if (*fmt!='%'){ PC(*fmt); continue; }
        fmt++; int zero=0,left=0,w=0;
        while(*fmt=='0'||*fmt=='-'){ if(*fmt=='0') zero=1; else left=1; fmt++; }
        while(isdigit(*fmt)) w=w*10+(*fmt++-'0');
        while(*fmt=='l') fmt++;
        switch(*fmt){
        case 'd': case 'i': { int v=va_arg(ap,int); pos=pnum(buf,pos,n,v<0?(uint32_t)-v:(uint32_t)v,10,w,zero,v<0,left); break; }
        case 'u': pos=pnum(buf,pos,n,va_arg(ap,uint32_t),10,w,zero,0,left); break;
        case 'x': pos=pnum(buf,pos,n,va_arg(ap,uint32_t),16,w,zero,0,left); break;
        case 'c': PC((char)va_arg(ap,int)); break;
        case 's': { const char *s=va_arg(ap,const char*); if(!s) s="(null)"; int l=strlen(s),pad=w>l?w-l:0;
            if(!left) while(pad--) PC(' '); while(*s) PC(*s++); if(left) while(pad--) PC(' '); break; }
        case '%': PC('%'); break;
        default: PC('%'); PC(*fmt); break;
        }
    }
    if(n) buf[pos<(int)n?pos:(int)n-1]=0;
    return pos;
}
int snprintf(char *b, size_t n, const char *f, ...){ va_list ap; va_start(ap,f); int r=vsnprintf(b,n,f,ap); va_end(ap); return r; }
int fprintf(int fd, const char *f, ...){
    char b[512]; va_list ap; va_start(ap,f); int n=vsnprintf(b,sizeof b,f,ap); va_end(ap);
    if (n>(int)sizeof b-1) n=sizeof b-1; return write(fd,b,n);
}
int printf(const char *f, ...){
    char b[512]; va_list ap; va_start(ap,f); int n=vsnprintf(b,sizeof b,f,ap); va_end(ap);
    if (n>(int)sizeof b-1) n=sizeof b-1; return write(1,b,n);
}
int puts(const char *s){ write(1,s,strlen(s)); write(1,"\n",1); return 0; }
int putchar(int c){ char ch=c; write(1,&ch,1); return c; }
int tty_flags(int fd){ int f=-1; if (ioctl(fd,0x7001,(int)&f)<0) return -1; return f; }
int isatty(int fd){ return tty_flags(fd)>=0; }
void tty_setflags(int fd, int f){ ioctl(fd,0x7002,f); }

void exit(int c){ S1(1,c); for(;;); }

int msleep(int ms){ uint32_t ts[2]={ms/1000,(ms%1000)*1000000}; return sc(162,(int)ts,0,0,0,0); }
int ticks(void){ uint32_t ts[2]; sc(265,1,(int)ts,0,0,0); return ts[0]*100+ts[1]/10000000; }
static int mode_to_type(uint32_t m){ switch(m&0170000){ case 0040000: return T_DIR; case 0100000: return T_REG; case 0020000: return T_DEV; case 0140000: return T_SOCK; default: return 5; } }
static void conv_stat(const uint8_t *o, struct nx_stat *s){
    s->mode=*(const uint32_t*)(o+16); s->type=mode_to_type(s->mode); s->size=*(const uint32_t*)(o+44); s->mtime=*(const uint32_t*)(o+72);
}
int stat(const char *p, struct nx_stat *s){ uint8_t b[96]; int r=sc(195,(int)p,(int)b,0,0,0); if(r==0) conv_stat(b,s); return r; }
int fstat(int fd, struct nx_stat *s){ uint8_t b[96]; int r=sc(197,fd,(int)b,0,0,0); if(r==0) conv_stat(b,s); return r; }
int getdents(int fd, struct nx_dirent *d, int bytes){
    int max=bytes/(int)sizeof *d; if(max<1) return -22;
    static uint8_t buf[2048]; int want=max*80; if(want>(int)sizeof buf) want=sizeof buf;
    int r=sc(220,fd,(int)buf,want,0,0); if(r<=0) return r;
    int k=0, off=0; uint32_t lastoff=0;
    while (off<r && k<max){
        uint8_t *e=buf+off; int rl=*(uint16_t*)(e+16); int dt=e[18];
        d[k].type= dt==4?T_DIR: dt==8?T_REG: dt==2?T_DEV: dt==12?T_SOCK: 5;
        strncpy(d[k].name,(char*)e+19,59); d[k].name[59]=0;
        lastoff=*(uint32_t*)(e+8); off+=rl; k++;
    }
    if (off<r) sc(19,fd,(int)lastoff,0,0,0);
    return k;
}
struct sun { uint16_t fam; char path[108]; };
static int sc102(int call, uint32_t *a){ return sc(102,call,(int)a,0,0,0); }
int usocket(void){ uint32_t a[3]={1,1,0}; return sc102(1,a); }
static int mkaddr(struct sun *s,const char *p){ s->fam=1; strncpy(s->path,p,107); s->path[107]=0; return 2+strlen(s->path)+1; }
int ubind(int fd,const char *p){ struct sun s; uint32_t a[3]={fd,(uint32_t)&s,mkaddr(&s,p)}; return sc102(2,a); }
int uconnect(int fd,const char *p){ struct sun s; uint32_t a[3]={fd,(uint32_t)&s,mkaddr(&s,p)}; return sc102(3,a); }
int ulisten(int fd){ uint32_t a[2]={fd,8}; return sc102(4,a); }
int uaccept(int fd){ uint32_t a[3]={fd,0,0}; return sc102(5,a); }
