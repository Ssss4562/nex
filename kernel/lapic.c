/* Local APIC timer: fallback tick source when the 8259/PIT IRQ0 never arrives (common on modern laptops where the legacy
   interrupt path is not wired the way an old PC would). The LAPIC timer interrupts the CPU directly - no PIC/IOAPIC needed.
   Calibrated against PIT channel 2 (gate/OUT are readable by polling, they do not need interrupts). */
#include "kernel.h"

int lapic_mode;                       /* 1: LAPIC timer provides vector 32 (IRQ0 path) */
static volatile uint32_t *lapic;
static uint32_t lapic_phys;

static void cpuid1(uint32_t *a,uint32_t *b,uint32_t *c,uint32_t *d){ asm volatile("cpuid":"=a"(*a),"=b"(*b),"=c"(*c),"=d"(*d):"a"(1)); }
static uint64_t rdmsr64(uint32_t m){ uint32_t lo,hi; asm volatile("rdmsr":"=a"(lo),"=d"(hi):"c"(m)); return ((uint64_t)hi<<32)|lo; }
static void wrmsr64(uint32_t m,uint64_t v){ asm volatile("wrmsr"::"c"(m),"a"((uint32_t)v),"d"((uint32_t)(v>>32))); }
static inline uint32_t lr(uint32_t o){ return lapic[o>>2]; }
static inline void lw(uint32_t o,uint32_t v){ lapic[o>>2]=v; }

/* before paging is set up: make sure the 4 MB page holding the LAPIC registers gets mapped (uncached) */
void lapic_early(void){
#if CONFIG_LAPIC_TIMER_FALLBACK
    uint32_t a,b,c,d; cpuid1(&a,&b,&c,&d);
    if (!(d&(1u<<9))) return;                                   /* no on-chip APIC */
    lapic_phys=(uint32_t)(rdmsr64(0x1B)&0xFFFFF000u);
    if (!lapic_phys) lapic_phys=0xFEE00000u;
    for (int i=0;i<16;i++) if (!vmm_mmio_hint[i]){ vmm_mmio_hint[i]=lapic_phys; break; }
#endif
}
static void lapic_map(void){ if (lapic_phys && !lapic) lapic=(volatile uint32_t*)ioremap(lapic_phys); }
int lapic_present(void){ lapic_map(); return lapic!=NULL; }

/* wait ~ms (<=54) using PIT channel 2 in one-shot mode, polled */
static void pit2_wait_ms(int ms){
    uint32_t cnt=1193182u*ms/1000u; if (cnt>65535) cnt=65535;
    uint8_t v=(inb(0x61)&~0x02)|0x01;                            /* speaker off, gate on */
    outb(0x61,v&~1u);
    outb(0x43,0xB0); outb(0x42,cnt&0xFF); outb(0x42,cnt>>8);
    outb(0x61,v);                                                /* rising edge on the gate starts the count */
    for (uint32_t i=0;i<20000000u && !(inb(0x61)&0x20);i++);
}
/* true if the 8259/PIT tick counter moved within ~total_ms */
int irq0_alive(int total_ms){
    for (int t=0;t<total_ms;t+=25){ if (ticks) return 1; pit2_wait_ms(25); }
    return ticks!=0;
}
int lapic_timer_start(int hz){
    lapic_map();
    if (!lapic) return -1;
    uint64_t base=rdmsr64(0x1B);
    if (!(base&(1u<<11))) wrmsr64(0x1B,base|(1u<<11));          /* enable the APIC if firmware left it off */
    lw(0xF0,0x1FF);                                              /* software enable, spurious vector 0xFF */
    lw(0x80,0);                                                  /* TPR = 0: accept everything */
    lw(0x3E0,0x3);                                               /* divide by 16 */
    lw(0x320,0x10000|32);                                        /* LVT timer: masked, vector 32 */
    lw(0x380,0xFFFFFFFFu);
    pit2_wait_ms(50);
    uint32_t left=lr(0x390), per50=0xFFFFFFFFu-left;
    if (per50<1000) return -2;                                   /* counter did not run */
    uint32_t count=(per50/(uint32_t)hz)*20u+((per50%(uint32_t)hz)*20u)/(uint32_t)hz;   /* per50*20/hz without 64-bit division */
    klogf("[lapic] id %u, timer calibrated: %u counts / 50 ms (bus clock ~%u kHz) -> %u counts per tick at %d Hz\n",lr(0x20)>>24,per50,per50*16/50,count,hz);
    lw(0x320,(1u<<17)|32);                                       /* periodic, vector 32 */
    lw(0x380,count);
    lapic_mode=1;
    return 0;
}
void lapic_eoi(void){ if (lapic) lw(0xB0,0); }
