#include "kernel.h"

void *memcpy(void *d, const void *s, size_t n){ void *r=d; asm volatile("rep movsb":"+D"(d),"+S"(s),"+c"(n)::"memory"); return r; }
void *memset(void *d, int c, size_t n){ void *r=d; asm volatile("rep stosb":"+D"(d),"+c"(n):"a"(c):"memory"); return r; }
void *memmove(void *d, const void *s, size_t n){
    if (d <= s || (uint8_t*)d >= (uint8_t*)s + n) return memcpy(d, s, n);
    uint8_t *dd=(uint8_t*)d+n, *ss=(uint8_t*)s+n;
    while (n--) *--dd = *--ss;
    return d;
}
int memcmp(const void *a, const void *b, size_t n){
    const uint8_t *x=a,*y=b;
    for (size_t i=0;i<n;i++) if (x[i]!=y[i]) return x[i]-y[i];
    return 0;
}
size_t strlen(const char *s){ size_t n=0; while(s[n]) n++; return n; }
int strcmp(const char *a, const char *b){ while(*a && *a==*b){a++;b++;} return (uint8_t)*a-(uint8_t)*b; }
int strncmp(const char *a, const char *b, size_t n){
    while(n && *a && *a==*b){a++;b++;n--;}
    return n ? (uint8_t)*a-(uint8_t)*b : 0;
}
char *strcpy(char *d, const char *s){ char *r=d; while((*d++=*s++)); return r; }
char *strncpy(char *d, const char *s, size_t n){
    size_t i=0; for(;i<n && s[i];i++) d[i]=s[i];
    for(;i<n;i++) d[i]=0; return d;
}
char *strcat(char *d, const char *s){ strcpy(d+strlen(d),s); return d; }
char *strchr(const char *s, int c){ for(;*s;s++) if(*s==(char)c) return (char*)s; return c==0?(char*)s:NULL; }
char *strstr(const char *h, const char *n){ size_t l=strlen(n); if(!l) return (char*)h; for(;*h;h++) if(*h==*n && !strncmp(h,n,l)) return (char*)h; return NULL; }
char *strncat(char *d, const char *s, size_t n){ char *r=d; while(*d) d++; while(n-- && *s) *d++=*s++; *d=0; return r; }
char *strrchr(const char *s, int c){ const char *r=NULL; for(;*s;s++) if(*s==(char)c) r=s; return (char*)r; }

static int put_num(char *out, int pos, int n, uint32_t v, int base, int upper, int width, int zero, int neg, int left){
    char tmp[16]; int l=0;
    const char *dg = upper ? "0123456789ABCDEF" : "0123456789abcdef";
    if (v==0) tmp[l++]='0';
    while (v){ tmp[l++]=dg[v%base]; v/=base; }
    int total = l + (neg?1:0);
    int pad = width>total ? width-total : 0;
    #define PUT(c) do{ if(pos<n-1) out[pos]=(c); pos++; }while(0)
    if (!left && !zero) while(pad--) PUT(' ');
    if (neg) PUT('-');
    if (!left && zero) while(pad--) PUT('0');
    while (l) PUT(tmp[--l]);
    if (left) while(pad--) PUT(' ');
    return pos;
}
int kvsnprintf(char *buf, size_t n, const char *fmt, va_list ap){
    int pos=0;
    #define PUTC(c) do{ if(pos<(int)n-1) buf[pos]=(c); pos++; }while(0)
    for (; *fmt; fmt++){
        if (*fmt!='%'){ PUTC(*fmt); continue; }
        fmt++;
        int zero=0,left=0,width=0;
        while (*fmt=='0'||*fmt=='-'){ if(*fmt=='0') zero=1; else left=1; fmt++; }
        while (*fmt>='0'&&*fmt<='9'){ width=width*10+(*fmt-'0'); fmt++; }
        while (*fmt=='l') fmt++;
        switch (*fmt){
        case 'd': case 'i': { int v=va_arg(ap,int); pos=put_num(buf,pos,n,v<0?(uint32_t)-v:(uint32_t)v,10,0,width,zero,v<0,left); break; }
        case 'u': pos=put_num(buf,pos,n,va_arg(ap,uint32_t),10,0,width,zero,0,left); break;
        case 'x': pos=put_num(buf,pos,n,va_arg(ap,uint32_t),16,0,width,zero,0,left); break;
        case 'X': pos=put_num(buf,pos,n,va_arg(ap,uint32_t),16,1,width,zero,0,left); break;
        case 'p': PUTC('0'); PUTC('x'); pos=put_num(buf,pos,n,va_arg(ap,uint32_t),16,0,8,1,0,0); break;
        case 'c': PUTC((char)va_arg(ap,int)); break;
        case 's': { const char *s=va_arg(ap,const char*); if(!s) s="(null)"; int l=strlen(s); int pad=width>l?width-l:0;
            if(!left) while(pad--) PUTC(' ');
            while(*s) PUTC(*s++);
            if(left) while(pad--) PUTC(' '); break; }
        case '%': PUTC('%'); break;
        default: PUTC('%'); PUTC(*fmt); break;
        }
    }
    if (n) buf[pos<(int)n?pos:(int)n-1]=0;
    return pos;
}
int ksnprintf(char *buf, size_t n, const char *fmt, ...){
    va_list ap; va_start(ap,fmt); int r=kvsnprintf(buf,n,fmt,ap); va_end(ap); return r;
}

#define KLOG_SIZE 262144          /* 256 KB: a whole boot on real hardware (PCI, USB, ACPI, drivers) does not fit in 16 KB */
static char klog[KLOG_SIZE]; static uint32_t klog_head, klog_len;
uint32_t klog_total;
void klog_put(char c){
    klog_total++;
    klog[(klog_head+klog_len)%KLOG_SIZE]=c;
    if (klog_len<KLOG_SIZE) klog_len++; else klog_head=(klog_head+1)%KLOG_SIZE;
}
uint32_t klog_oldest(void){ return klog_total-klog_len; }
int klog_tail(uint32_t *pos, char *buf, int max){      /* bytes logged since *pos (advances it); lost data is skipped */
    uint32_t oldest=klog_total-klog_len; if (*pos<oldest) *pos=oldest;
    int n=0; while (n<max && *pos<klog_total){ buf[n++]=klog[(klog_head+(*pos-oldest))%KLOG_SIZE]; (*pos)++; }
    return n;
}
int klog_read(char *buf, int max){
    int n = klog_len<(uint32_t)max ? (int)klog_len : max;
    for (int i=0;i<n;i++) buf[i]=klog[(klog_head+i)%KLOG_SIZE];
    return n;
}
void kprintf(const char *fmt, ...){
    char b[256]; va_list ap; va_start(ap,fmt); int n=kvsnprintf(b,sizeof b,fmt,ap); va_end(ap);
    if (n>(int)sizeof b-1) n=sizeof b-1;
    for (int i=0;i<n;i++) klog_put(b[i]);
    console_write(b,n);
}
void klogf(const char *fmt, ...){
    char b[320]; va_list ap; va_start(ap,fmt);
    int p=ksnprintf(b,sizeof b,"[%5u.%02u] ",ticks/100,ticks%100);
    int n=kvsnprintf(b+p,sizeof b-p,fmt,ap); va_end(ap);
    n+=p; if (n>(int)sizeof b-1) n=sizeof b-1;
    for (int i=0;i<n;i++) klog_put(b[i]);
    /* "quiet": keep the ring buffer (dmesg) but only show problems on the console */
    if (klog_quiet && !strstr(b,"ERROR") && !strstr(b,"WARN") && !strstr(b,"FATAL") && !strstr(b,"fail") && !strstr(b,"EXCEPTION")) return;
    console_write(b,n);
}
void panic(const char *msg){
    asm volatile("cli");
    kprintf("\x1b[1;31m*** KERNEL PANIC: %s\x1b[0m\n", msg);
    for(;;) asm volatile("hlt");
}
