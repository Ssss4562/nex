/* Nex ARM bring-up kernel (ARMv7-A, QEMU "virt"): PL011 UART console, CPU id, device tree probe (memory, bootargs, model),
   GICv2 + generic physical timer tick. Processes, VFS, networking and the userland are NOT ported yet. */
#include <stdint.h>
#include <stddef.h>
#include "generated/autoconf.h"

int kprintf(const char *f, ...);

#define UART0 0x09000000u
#define GICD  0x08000000u
#define GICC  0x08010000u
static inline void w32(uint32_t a, uint32_t v){ *(volatile uint32_t*)a=v; }
static inline uint32_t r32(uint32_t a){ return *(volatile uint32_t*)a; }

void kputc(char c){
    if (c=='\n') kputc('\r');
    while (r32(UART0+0x18)&(1u<<5));      /* UARTFR.TXFF */
    w32(UART0,(uint8_t)c);
}

/* ------------------------------------------------------------ flattened device tree */
static uint32_t be32(const void *p){ const uint8_t *b=p; return ((uint32_t)b[0]<<24)|(b[1]<<16)|(b[2]<<8)|b[3]; }
static int str_eq(const char *a, const char *b){ while (*a && *a==*b){ a++; b++; } return *a==*b; }
static int str_pre(const char *a, const char *p){ while (*p){ if (*a++!=*p++) return 0; } return 1; }

static uint32_t dt_mem_base, dt_mem_size;
static void fdt_probe(const void *dtb){
    if (be32(dtb)!=0xd00dfeed){ kprintf("[dt] no device tree at %p (magic %08x)\n",dtb,be32(dtb)); return; }
    const uint8_t *base=dtb; uint32_t off_s=be32(base+8), off_str=be32(base+12), total=be32(base+4);
    kprintf("[dt] device tree at %p, %u bytes, version %u\n",dtb,total,be32(base+20));
    const uint32_t *p=(const uint32_t*)(base+off_s); const char *strs=(const char*)(base+off_str);
    int depth=0, in_mem=0, in_chosen=0;
    for (;;){
        uint32_t tok=be32(p++);
        if (tok==1){ const char *name=(const char*)p; uint32_t l=0; while (name[l]) l++; p+=(l+4)/4; depth++;
            in_mem = depth==2 && str_pre(name,"memory"); in_chosen = depth==2 && str_eq(name,"chosen"); }
        else if (tok==2){ depth--; in_mem=in_chosen=0; }
        else if (tok==3){ uint32_t len=be32(p), nameoff=be32(p+1); const uint8_t *val=(const uint8_t*)(p+2); const char *pn=strs+nameoff; p+=2+(len+3)/4;
            if (depth==1 && str_eq(pn,"model")) kprintf("[dt] model: %s\n",(const char*)val);
            if (depth==1 && str_eq(pn,"compatible")) kprintf("[dt] compatible: %s\n",(const char*)val);
            if (in_mem && str_eq(pn,"reg") && len>=16){ dt_mem_base=be32(val+4); dt_mem_size=be32(val+12); kprintf("[dt] memory: base %08x, size %u MB\n",dt_mem_base,dt_mem_size>>20); }
            if (in_chosen && str_eq(pn,"bootargs")) kprintf("[dt] bootargs: \"%s\" (built-in: \"%s\")\n",(const char*)val,CONFIG_CMDLINE);
        }
        else if (tok==4) continue;
        else break;
    }
}

/* ------------------------------------------------------------ CPU, GIC, timer */
static volatile uint32_t ticks;
static uint32_t timer_reload;

static void cpu_log(void){
    uint32_t midr, cpsr, sctlr, freq;
    asm volatile("mrc p15,0,%0,c0,c0,0":"=r"(midr));
    asm volatile("mrs %0,cpsr":"=r"(cpsr));
    asm volatile("mrc p15,0,%0,c1,c0,0":"=r"(sctlr));
    asm volatile("mrc p15,0,%0,c14,c0,0":"=r"(freq));
    kprintf("[cpu] MIDR %08x: implementer %02x (%s), architecture %u, part %03x, variant %u, revision %u\n",midr,midr>>24,((midr>>24)==0x41)?"ARM Ltd":"?",
            (midr>>16)&15,(midr>>4)&0xFFF,(midr>>20)&15,midr&15);
    kprintf("[cpu] CPSR %08x (mode %02x), SCTLR %08x (MMU %s, caches %s), counter frequency %u Hz\n",cpsr,cpsr&0x1F,sctlr,(sctlr&1)?"on":"off",(sctlr&4)?"on":"off",freq);
    timer_reload=freq/CONFIG_ARM_TIMER_HZ;
}
static void gic_init(void){
    w32(GICD,0);
    w32(GICD+0x400+28,0xA0A0A0A0);          /* priority of IRQs 28..31 */
    w32(GICD+0x100,1u<<30);                  /* ISENABLER0: PPI 14 = INTID 30 = non-secure physical timer */
    w32(GICC+4,0xFF);                        /* priority mask */
    w32(GICC,1); w32(GICD,1);
    kprintf("[gic] GICv2 distributor %08x, CPU interface %08x, ID %08x\n",GICD,GICC,r32(GICD+8));
}
static void timer_start(void){
    asm volatile("mcr p15,0,%0,c14,c2,0"::"r"(timer_reload));   /* CNTP_TVAL */
    asm volatile("mcr p15,0,%0,c14,c2,1"::"r"(1));              /* CNTP_CTL: enable, unmasked */
}
void irq_c(void){
    uint32_t iar=r32(GICC+0x0C), id=iar&0x3FF;
    if (id==30){ asm volatile("mcr p15,0,%0,c14,c2,0"::"r"(timer_reload)); ticks++; }
    w32(GICC+0x10,iar);                      /* EOI */
}
void exception_c(uint32_t kind, uint32_t lr, uint32_t spsr){
    static const char *n[]={"?","undefined instruction","supervisor call","prefetch abort","data abort"};
    uint32_t dfar=0, dfsr=0; asm volatile("mrc p15,0,%0,c6,c0,0":"=r"(dfar)); asm volatile("mrc p15,0,%0,c5,c0,0":"=r"(dfsr));
    kprintf("\n*** ARM EXCEPTION: %s at lr=%08x spsr=%08x (DFAR %08x DFSR %08x)\n",n[kind<5?kind:0],lr,spsr,dfar,dfsr);
}

void kmain(const void *dtb){
    kprintf("\nNex " CONFIG_VERSION "  ARM (ARMv7-A) bring-up kernel for QEMU virt  (built " __DATE__ " " __TIME__ ")\n");
    kprintf("[boot] running in SVC mode, DTB pointer %p\n",dtb);
    cpu_log();
    fdt_probe(dtb);
    gic_init();
    timer_start();
    asm volatile("cpsie i");
    kprintf("[irq] generic timer %d Hz on PPI 14, interrupts enabled; idle loop (no userland in this milestone)\n",CONFIG_ARM_TIMER_HZ);
    uint32_t last=0; int secs=0;
    for (;;){
        asm volatile("wfi");
        if (ticks-last>=CONFIG_ARM_TIMER_HZ){ last+=CONFIG_ARM_TIMER_HZ; secs++; if (secs<=5) kprintf("[time] uptime %d s (ticks %u)\n",secs,ticks); if (secs==5) kprintf("[boot] NEX-ARM-OK\n"); }
    }
}
