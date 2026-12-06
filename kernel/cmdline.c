/* Kernel command line: built-in CONFIG_CMDLINE followed by the boot loader's line (later words win).
   Words: "opt", "key=value", key="value with spaces". Known kernel parameters are consumed here; everything else is passed to init
   the way Linux does it: unknown "key=value" becomes an environment variable, other unknown words become arguments. "--" ends
   kernel parameters, everything after it goes to init as arguments.
   Parameters: init=PATH  quiet  nofb  video=WxH  usb  irq0off  fbmove  acpi_verbose  debug  console=...  mem=SIZE  hostname=NAME   */
#include "kernel.h"

static char cl[512];
int klog_quiet;

static const char *known[]={ "init","quiet","nofb","video","usb","irq0off","fbmove","acpi_verbose","debug","console","mem","hostname",
                             "loglevel","earlycon","root","rw","ro","noacpi","nomodeset","vga","splash",0 };

void cmdline_init(const char *boot){
    cl[0]=0;
    size_t n=0;
    if (CONFIG_CMDLINE[0]){ strncpy(cl,CONFIG_CMDLINE,sizeof cl-2); n=strlen(cl); }
    if (boot && *boot){ if (n) cl[n++]=' '; strncpy(cl+n,boot,sizeof cl-n-1); cl[sizeof cl-1]=0; }
    klog_quiet=cmdline_has("quiet");
}
const char *cmdline_all(void){ return cl; }

/* iterate words; returns pointer past the word, fills [*ws,*we) and splits at the first '=' */
static const char *next_word(const char *p, const char **ws, const char **we){
    while (*p==' ') p++;
    if (!*p) return NULL;
    *ws=p; int q=0;
    while (*p && (q || *p!=' ')){ if (*p=='"') q=!q; p++; }
    *we=p; return p;
}
static int key_is(const char *ws, const char *we, const char *key){
    size_t kl=strlen(key); const char *eq=ws; while (eq<we && *eq!='=') eq++;
    return (size_t)(eq-ws)==kl && !memcmp(ws,key,kl);
}
int cmdline_has(const char *opt){
    const char *p=cl, *ws, *we;
    while ((p=next_word(p,&ws,&we))) if (key_is(ws,we,opt)) return 1;
    return 0;
}
/* value of key=value (last occurrence); quotes removed. Returns 1 if the key is present (value may be empty). */
int cmdline_get(const char *key, char *out, int n){
    const char *p=cl, *ws, *we; int found=0;
    while ((p=next_word(p,&ws,&we))) if (key_is(ws,we,key)){
        const char *v=ws; while (v<we && *v!='=') v++; if (v<we) v++;
        int i=0; for (;v<we && i<n-1;v++) if (*v!='"') out[i++]=*v;
        out[i]=0; found=1;
    }
    return found;
}
long cmdline_int(const char *key, long def){
    char b[24]; if (!cmdline_get(key,b,sizeof b) || !b[0]) return def;
    long v=0; const char *s=b; while (*s>='0'&&*s<='9') v=v*10+(*s++-'0');
    if (*s=='k'||*s=='K') v<<=10; else if (*s=='m'||*s=='M') v<<=20; else if (*s=='g'||*s=='G') v<<=30;
    return v;
}
/* arguments and environment for init: copies words into 'store'; fills argv (after argv[0]) and envp (after the defaults already there) */
void cmdline_init_args(char *store, int storesz, char **argv, int *argc, int argmax, char **envp, int *envc, int envmax){
    const char *p=cl, *ws, *we; int sp=0, after_dd=0;
    while ((p=next_word(p,&ws,&we))){
        int len=(int)(we-ws);
        if (!after_dd && len==2 && ws[0]=='-' && ws[1]=='-'){ after_dd=1; continue; }
        const char *eq=ws; while (eq<we && *eq!='=') eq++;
        int isk=0; if (!after_dd){ for (int i=0;known[i];i++) if (key_is(ws,we,known[i])){ isk=1; break; } }
        if (isk) continue;
        if (sp+len+1>storesz) break;
        char *d=store+sp; int o=0; for (const char *c=ws;c<we;c++) if (*c!='"') d[o++]=*c; d[o]=0; sp+=o+1;
        if (!after_dd && eq<we && *envc<envmax-1) envp[(*envc)++]=d;
        else if (*argc<argmax-1) argv[(*argc)++]=d;
    }
    argv[*argc]=NULL; envp[*envc]=NULL;
}
