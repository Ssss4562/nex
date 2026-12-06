/* ACPICA OS services layer (AcpiOs*): the glue between the ACPICA AML interpreter and the Nex kernel.
   The kernel is single-CPU and not preemptible in kernel mode, so locks only have to protect against interrupt handlers. */
#include "kernel.h"
#undef ETIMEDOUT
#include "acpi.h"
#include "accommon.h"

extern uint32_t acpi_rsdp_phys;                       /* found by acpi.c */

/* ---------- time ---------- */
static void os_sleep_ticks(uint32_t t){
    if (!t) t=1;
    if (!current || current==tasks[0]){ uint32_t end=ticks+t; while ((int32_t)(ticks-end)<0) asm volatile("sti; hlt"); return; }
    static int chan; current->wake_tick=ticks+t; sleep_on(&chan); current->wake_tick=0;
}
void AcpiOsSleep(UINT64 ms){ os_sleep_ticks((uint32_t)((ms+9)/10)); }
void AcpiOsStall(UINT32 us){ while (us-- > 0) asm volatile("outb %%al,$0x80"::"a"(0)); }
UINT64 AcpiOsGetTimer(void){ return (UINT64)ticks*100000u; }       /* 100 ns units */
ACPI_THREAD_ID AcpiOsGetThreadId(void){ return current?(ACPI_THREAD_ID)(current->pid+1):1; }

/* ---------- init / tables ---------- */
ACPI_STATUS AcpiOsInitialize(void){ return AE_OK; }
ACPI_STATUS AcpiOsTerminate(void){ return AE_OK; }
ACPI_PHYSICAL_ADDRESS AcpiOsGetRootPointer(void){ return (ACPI_PHYSICAL_ADDRESS)acpi_rsdp_phys; }
ACPI_STATUS AcpiOsPredefinedOverride(const ACPI_PREDEFINED_NAMES *p, ACPI_STRING *nv){ *nv=NULL; return AE_OK; }
ACPI_STATUS AcpiOsTableOverride(ACPI_TABLE_HEADER *e, ACPI_TABLE_HEADER **n){ *n=NULL; return AE_OK; }
ACPI_STATUS AcpiOsPhysicalTableOverride(ACPI_TABLE_HEADER *e, ACPI_PHYSICAL_ADDRESS *a, UINT32 *l){ *a=0; return AE_OK; }

/* ---------- memory ---------- */
void *AcpiOsAllocate(ACPI_SIZE n){ return kmalloc(n); }
void AcpiOsFree(void *p){ if (p) kfree(p); }
void *AcpiOsMapMemory(ACPI_PHYSICAL_ADDRESS pa, ACPI_SIZE len){ return vmm_ioremap_dyn((uint32_t)pa,(uint32_t)len); }
void AcpiOsUnmapMemory(void *p, ACPI_SIZE len){ (void)p; (void)len; }          /* mappings are permanent and shared */
ACPI_STATUS AcpiOsGetPhysicalAddress(void *lv, ACPI_PHYSICAL_ADDRESS *pa){ *pa=(ACPI_PHYSICAL_ADDRESS)(uint32_t)lv; return AE_OK; }
BOOLEAN AcpiOsReadable(void *p, ACPI_SIZE n){ return TRUE; }
BOOLEAN AcpiOsWritable(void *p, ACPI_SIZE n){ return TRUE; }
ACPI_STATUS AcpiOsReadMemory(ACPI_PHYSICAL_ADDRESS a, UINT64 *v, UINT32 w){
    void *p=vmm_ioremap_dyn((uint32_t)a,w/8); if (!p) return AE_BAD_ADDRESS;
    switch (w){ case 8: *v=*(volatile uint8_t*)p; break; case 16: *v=*(volatile uint16_t*)p; break; case 32: *v=*(volatile uint32_t*)p; break;
        case 64: *v=*(volatile uint32_t*)p|((uint64_t)((volatile uint32_t*)p)[1]<<32); break; default: return AE_BAD_PARAMETER; }
    return AE_OK;
}
ACPI_STATUS AcpiOsWriteMemory(ACPI_PHYSICAL_ADDRESS a, UINT64 v, UINT32 w){
    void *p=vmm_ioremap_dyn((uint32_t)a,w/8); if (!p) return AE_BAD_ADDRESS;
    switch (w){ case 8: *(volatile uint8_t*)p=(uint8_t)v; break; case 16: *(volatile uint16_t*)p=(uint16_t)v; break; case 32: *(volatile uint32_t*)p=(uint32_t)v; break;
        case 64: *(volatile uint32_t*)p=(uint32_t)v; ((volatile uint32_t*)p)[1]=(uint32_t)(v>>32); break; default: return AE_BAD_PARAMETER; }
    return AE_OK;
}

/* ---------- I/O ports and PCI config ---------- */
ACPI_STATUS AcpiOsReadPort(ACPI_IO_ADDRESS a, UINT32 *v, UINT32 w){
    if (a>0xFFFF) return AE_BAD_ADDRESS;
    switch (w){ case 8: *v=inb((uint16_t)a); break; case 16: *v=inw((uint16_t)a); break; case 32: *v=inl((uint16_t)a); break; default: return AE_BAD_PARAMETER; }
    return AE_OK;
}
ACPI_STATUS AcpiOsWritePort(ACPI_IO_ADDRESS a, UINT32 v, UINT32 w){
    if (a>0xFFFF) return AE_BAD_ADDRESS;
    switch (w){ case 8: outb((uint16_t)a,(uint8_t)v); break; case 16: outw((uint16_t)a,(uint16_t)v); break; case 32: outl((uint16_t)a,v); break; default: return AE_BAD_PARAMETER; }
    return AE_OK;
}
ACPI_STATUS AcpiOsReadPciConfiguration(ACPI_PCI_ID *id, UINT32 reg, UINT64 *v, UINT32 w){
    uint32_t d=pci_read(id->Bus,id->Device,id->Function,(int)(reg&~3u)); uint32_t sh=(reg&3)*8;
    switch (w){ case 8: *v=(d>>sh)&0xFF; break; case 16: *v=(d>>sh)&0xFFFF; break; case 32: *v=d; break; default: return AE_BAD_PARAMETER; }
    return AE_OK;
}
ACPI_STATUS AcpiOsWritePciConfiguration(ACPI_PCI_ID *id, UINT32 reg, UINT64 v, UINT32 w){
    uint32_t o=reg&~3u, sh=(reg&3)*8, d=pci_read(id->Bus,id->Device,id->Function,(int)o);
    if (w==32) d=(uint32_t)v; else if (w==16) d=(d&~(0xFFFFu<<sh))|(((uint32_t)v&0xFFFF)<<sh); else if (w==8) d=(d&~(0xFFu<<sh))|(((uint32_t)v&0xFF)<<sh); else return AE_BAD_PARAMETER;
    pci_write(id->Bus,id->Device,id->Function,(int)o,d); return AE_OK;
}

/* ---------- locks and semaphores ---------- */
ACPI_STATUS AcpiOsCreateLock(ACPI_SPINLOCK *l){ *l=kzalloc(4); return *l?AE_OK:AE_NO_MEMORY; }
void AcpiOsDeleteLock(ACPI_SPINLOCK l){ kfree(l); }
ACPI_CPU_FLAGS AcpiOsAcquireLock(ACPI_SPINLOCK l){ return irq_save(); }
void AcpiOsReleaseLock(ACPI_SPINLOCK l, ACPI_CPU_FLAGS f){ irq_restore(f); }
struct os_sem { int count, max; };
ACPI_STATUS AcpiOsCreateSemaphore(UINT32 max, UINT32 init, ACPI_SEMAPHORE *h){ struct os_sem *s=kzalloc(sizeof *s); if(!s) return AE_NO_MEMORY; s->count=(int)init; s->max=(int)max; *h=s; return AE_OK; }
ACPI_STATUS AcpiOsDeleteSemaphore(ACPI_SEMAPHORE h){ kfree(h); return AE_OK; }
ACPI_STATUS AcpiOsWaitSemaphore(ACPI_SEMAPHORE h, UINT32 units, UINT16 timeout){
    struct os_sem *s=h; if (!s) return AE_BAD_PARAMETER;
    uint32_t deadline=ticks+((uint32_t)timeout+9)/10;
    for (;;){
        uint32_t f=irq_save();
        if (s->count>=(int)units){ s->count-=(int)units; irq_restore(f); return AE_OK; }
        irq_restore(f);
        if (timeout==0) return AE_TIME;
        if (timeout!=0xFFFF && (int32_t)(ticks-deadline)>=0) return AE_TIME;
        os_sleep_ticks(1);
    }
}
ACPI_STATUS AcpiOsSignalSemaphore(ACPI_SEMAPHORE h, UINT32 units){ struct os_sem *s=h; if(!s) return AE_BAD_PARAMETER; uint32_t f=irq_save(); s->count+=(int)units; irq_restore(f); return AE_OK; }

/* ---------- deferred work: a kernel thread runs callbacks that must not execute in interrupt context ---------- */
#define WQ 32
static struct { ACPI_OSD_EXEC_CALLBACK fn; void *ctx; } wq[WQ]; static int wq_h, wq_t, wq_busy, wq_thread;
static void kacpi_thread(void){
    for (;;){
        uint32_t f=irq_save();
        while (wq_h==wq_t){ current->wchan=&wq_h; current->wake_tick=0; current->state=T_SLEEP; schedule(); }
        ACPI_OSD_EXEC_CALLBACK fn=wq[wq_h%WQ].fn; void *ctx=wq[wq_h%WQ].ctx; wq_h++; wq_busy=1;
        irq_restore(f);
        fn(ctx);
        wq_busy=0;
    }
}
ACPI_STATUS AcpiOsExecute(ACPI_EXECUTE_TYPE t, ACPI_OSD_EXEC_CALLBACK fn, void *ctx){
    uint32_t f=irq_save();
    if (wq_t-wq_h>=WQ){ irq_restore(f); return AE_NO_MEMORY; }
    wq[wq_t%WQ].fn=fn; wq[wq_t%WQ].ctx=ctx; wq_t++;
    if (!wq_thread){ wq_thread=1; irq_restore(f); task_kthread(kacpi_thread,"kacpi"); f=irq_save(); }
    wakeup(&wq_h); irq_restore(f); return AE_OK;
}
void AcpiOsWaitEventsComplete(void){ for (int i=0;i<500 && (wq_h!=wq_t || wq_busy);i++) os_sleep_ticks(1); }

/* ---------- interrupts (SCI) ---------- */
static ACPI_OSD_HANDLER sci_handler; static void *sci_ctx;
static void sci_irq(struct regs *r){ (void)r; if (sci_handler) sci_handler(sci_ctx); }
ACPI_STATUS AcpiOsInstallInterruptHandler(UINT32 irq, ACPI_OSD_HANDLER h, void *ctx){
    if (irq>15) return AE_BAD_PARAMETER; if (sci_handler) return AE_ALREADY_EXISTS;
    sci_handler=h; sci_ctx=ctx; irq_install((int)irq,sci_irq); return AE_OK;
}
ACPI_STATUS AcpiOsRemoveInterruptHandler(UINT32 irq, ACPI_OSD_HANDLER h){ if (sci_handler!=h) return AE_NOT_EXIST; sci_handler=NULL; return AE_OK; }

/* ---------- output, misc ---------- */
/* printf for ACPICA: needs width/precision/zero-pad, %X, %.4s, %*, l/ll modifiers (the kernel's own vsnprintf is much simpler) */
static int os_vsnprintf(char *o, int n, const char *f, va_list ap){
    int w=0;
#define PUT(c) do { if (w+1<n) o[w]=(char)(c); w++; } while (0)
    for (; *f; f++){
        if (*f!='%'){ PUT(*f); continue; }
        f++; int zero=0, left=0, plus=0, width=0, prec=-1, lng=0;
        for (;; f++){ if (*f=='0') zero=1; else if (*f=='-') left=1; else if (*f=='+') plus=1; else if (*f==' '||*f=='#') ; else break; }
        if (*f=='*'){ width=va_arg(ap,int); if (width<0){ left=1; width=-width; } f++; } else while (*f>='0'&&*f<='9') width=width*10+(*f++-'0');
        if (*f=='.'){ f++; prec=0; if (*f=='*'){ prec=va_arg(ap,int); f++; } else while (*f>='0'&&*f<='9') prec=prec*10+(*f++-'0'); }
        while (*f=='l'||*f=='h'||*f=='z'||*f=='t'||*f=='j'){ if (*f=='l') lng++; f++; }
        char tmp[40]; const char *str=tmp; int len=0; int neg=0;
        switch (*f){
        case '%': PUT('%'); continue;
        case 'c': tmp[0]=(char)va_arg(ap,int); len=1; break;
        case 's': str=va_arg(ap,const char*); if(!str) str="(null)"; while (str[len] && (prec<0||len<prec)) len++; break;
        case 'p': { uint32_t v=(uint32_t)va_arg(ap,void*); tmp[0]='0'; tmp[1]='x'; len=2; for (int sh=28;sh>=0;sh-=4) tmp[len++]="0123456789abcdef"[(v>>sh)&15]; break; }
        case 'd': case 'i': case 'u': case 'x': case 'X': case 'o': {
            uint64_t v; int base=(*f=='x'||*f=='X')?16:(*f=='o')?8:10; const char *dig=(*f=='X')?"0123456789ABCDEF":"0123456789abcdef";
            if (*f=='d'||*f=='i'){ int64_t sv=(lng>=2)?va_arg(ap,int64_t):(int64_t)va_arg(ap,int); if (sv<0){ neg=1; v=(uint64_t)(-sv); } else v=(uint64_t)sv; }
            else v=(lng>=2)?va_arg(ap,uint64_t):(uint64_t)va_arg(ap,unsigned int);
            char r[24]; int rl=0; uint32_t lo=(uint32_t)v, hi=(uint32_t)(v>>32);
            if (base==10){                                              /* 64-bit decimal without libgcc: repeated 32-bit long division */
                uint32_t parts[2]={hi,lo}; int nz=(hi!=0)||(lo!=0);
                while (nz){ uint32_t r2=0; for (int i=0;i<2;i++){ uint32_t cur=parts[i], q; uint32_t rr=r2; __asm__("divl %3":"=a"(q),"=d"(rr):"0"(cur),"r"(10u),"1"(r2)); parts[i]=q; r2=rr; }
                    r[rl++]='0'+(char)r2; nz=(parts[0]!=0)||(parts[1]!=0); }
            } else { int sh=(base==16)?4:3; uint64_t t=v; while (t){ r[rl++]=dig[(uint32_t)(t&((1u<<sh)-1))]; t>>=sh; } }
            if (!rl) r[rl++]='0';
            while (rl<prec) r[rl++]='0';
            if (neg) tmp[len++]='-'; else if (plus) tmp[len++]='+';
            while (rl) tmp[len++]=r[--rl];
            break; }
        default: PUT('%'); PUT(*f); continue;
        }
        int pad=width>len?width-len:0;
        if (!left && !zero) while (pad-->0) PUT(' ');
        if (!left && zero && *f!='s' && *f!='c'){ int sgn=(len&&(str[0]=='-'||str[0]=='+')); if (sgn){ PUT(str[0]); str++; len--; } while (pad-->0) PUT('0'); }
        for (int i=0;i<len;i++) PUT(str[i]);
        if (left) while (pad-->0) PUT(' ');
    }
    if (n>0) o[w<n?w:n-1]=0;
    return w;
#undef PUT
}
/* ACPICA is chatty at boot (table banners); show its output only with "acpi_verbose" on the kernel command line, always show errors */
extern int cmdline_has(const char *opt);
static void os_emit(const char *b){
    static int line_start=1, show;
    if (line_start){ show=cmdline_has("acpi_verbose") || strstr(b,"Error")||strstr(b,"Exception")||strstr(b,"Fatal")||strstr(b,"Warning")||strstr(b,"Aborting"); }
    if (show) klogf("[aml] %s",b);
    size_t l=strlen(b); line_start=(l && b[l-1]=='\n');
}
void ACPI_INTERNAL_VAR_XFACE AcpiOsPrintf(const char *fmt, ...){ char b[256]; va_list ap; va_start(ap,fmt); os_vsnprintf(b,sizeof b,fmt,ap); va_end(ap); os_emit(b); }
void AcpiOsVprintf(const char *fmt, va_list ap){ char b[256]; os_vsnprintf(b,sizeof b,fmt,ap); os_emit(b); }
void AcpiOsRedirectOutput(void *dest){ (void)dest; }
ACPI_STATUS AcpiOsSignal(UINT32 fn, void *info){ if (fn==ACPI_SIGNAL_FATAL) klogf("[acpi] AML fatal error signalled\n"); return AE_OK; }
ACPI_STATUS AcpiOsEnterSleep(UINT8 state, UINT32 a, UINT32 b){ return AE_OK; }
ACPI_STATUS AcpiOsGetLine(char *b, UINT32 n, UINT32 *r){ return AE_NOT_IMPLEMENTED; }
