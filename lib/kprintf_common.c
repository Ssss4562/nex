/* Small freestanding printf shared by the x86_64 and ARM bring-up kernels.
   The architecture provides: void kputc(char c);
   Supports: %c %s %d %i %u %x %X %p %% with flags 0 and width, and the length modifiers l / ll / z. */
#include <stdarg.h>
#include <stddef.h>
#include <stdint.h>

void kputc(char c);

static int put_num(unsigned long long v, int base, int upper, int neg, int width, int zero){
    char t[32]; int n=0; const char *dg=upper?"0123456789ABCDEF":"0123456789abcdef";
    if (!v) { t[n++]='0'; }
    while (v){ t[n++]=dg[v%base]; v/=base; }
    int len=n+(neg?1:0), pad=width>len?width-len:0, out=0;
    if (!zero) while (pad-->0){ kputc(' '); out++; }
    if (neg){ kputc('-'); out++; }
    if (zero) while (pad-->0){ kputc('0'); out++; }
    while (n--){ kputc(t[n]); out++; }
    return out;
}
int kvprintf(const char *f, va_list ap){
    int out=0;
    for (; *f; f++){
        if (*f!='%'){ kputc(*f); out++; continue; }
        f++; int zero=0, width=0, lng=0;
        if (*f=='0'){ zero=1; f++; }
        while (*f>='0' && *f<='9'){ width=width*10+(*f-'0'); f++; }
        while (*f=='l' || *f=='z'){ lng++; f++; }
        switch (*f){
        case 'c': kputc((char)va_arg(ap,int)); out++; break;
        case 's': { const char *s=va_arg(ap,const char*); if(!s) s="(null)"; int l=0; while(s[l]) l++; int pad=width>l?width-l:0; while(pad--){ kputc(' '); out++; } while(*s){ kputc(*s++); out++; } break; }
        case 'd': case 'i': { long long v= lng>=2 ? va_arg(ap,long long) : lng ? (long long)va_arg(ap,long) : va_arg(ap,int);
                    out+=put_num(v<0?(unsigned long long)-v:(unsigned long long)v,10,0,v<0,width,zero); break; }
        case 'u': { unsigned long long v= lng>=2 ? va_arg(ap,unsigned long long) : lng ? (unsigned long long)va_arg(ap,unsigned long) : va_arg(ap,unsigned); out+=put_num(v,10,0,0,width,zero); break; }
        case 'x': case 'X': { unsigned long long v= lng>=2 ? va_arg(ap,unsigned long long) : lng ? (unsigned long long)va_arg(ap,unsigned long) : va_arg(ap,unsigned); out+=put_num(v,16,*f=='X',0,width,zero); break; }
        case 'p': { kputc('0'); kputc('x'); out+=2; out+=put_num((unsigned long long)(uintptr_t)va_arg(ap,void*),16,0,0,sizeof(void*)*2,1); break; }
        case '%': kputc('%'); out++; break;
        case 0: return out;
        default: kputc('%'); kputc(*f); out+=2; break;
        }
    }
    return out;
}
int kprintf(const char *f, ...){ va_list ap; va_start(ap,f); int r=kvprintf(f,ap); va_end(ap); return r; }
