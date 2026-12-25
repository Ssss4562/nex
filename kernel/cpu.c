#include "kernel.h"

/* ---------- GDT / TSS ---------- */
struct gdt_entry { uint16_t lo, base_lo; uint8_t base_mid, access, gran, base_hi; } __attribute__((packed));
struct tss_t { uint32_t prev, esp0, ss0, esp1, ss1, esp2, ss2, cr3, eip, eflags, eax, ecx, edx, ebx, esp, ebp, esi, edi, es, cs, ss, ds, fs, gs, ldt; uint16_t trap, iomap; } __attribute__((packed));
static struct gdt_entry gdt[7];
static struct tss_t tss;
static struct { uint16_t limit; uint32_t base; } __attribute__((packed)) gdtp;

static void gdt_set(int i, uint32_t base, uint32_t limit, uint8_t access, uint8_t gran){
    gdt[i].lo=limit&0xFFFF; gdt[i].base_lo=base&0xFFFF; gdt[i].base_mid=(base>>16)&0xFF;
    gdt[i].access=access; gdt[i].gran=((limit>>16)&0x0F)|(gran&0xF0); gdt[i].base_hi=(base>>24)&0xFF;
}
void tss_set_stack(uint32_t esp0){ tss.esp0=esp0; }
void gdt_set_tls(uint32_t base){ gdt_set(6,base,0xFFFFF,0xF2,0xCF); }
void gdt_init(void){
    gdt_set(0,0,0,0,0);
    gdt_set(1,0,0xFFFFF,0x9A,0xCF);
    gdt_set(2,0,0xFFFFF,0x92,0xCF);
    gdt_set(3,0,0xFFFFF,0xFA,0xCF);
    gdt_set(4,0,0xFFFFF,0xF2,0xCF);
    gdt_set(6,0,0xFFFFF,0xF2,0xCF);
    memset(&tss,0,sizeof tss);
    tss.ss0=0x10; tss.iomap=sizeof tss;
    gdt_set(5,(uint32_t)&tss,sizeof tss-1,0x89,0x00);
    gdtp.limit=sizeof gdt-1; gdtp.base=(uint32_t)gdt;
    asm volatile("lgdt %0\n mov $0x10,%%ax\n mov %%ax,%%ds\n mov %%ax,%%es\n mov %%ax,%%fs\n mov %%ax,%%gs\n mov %%ax,%%ss\n ljmp $0x08,$1f\n1:\n"
                 "mov $0x2B,%%ax\n ltr %%ax"::"m"(gdtp):"eax","memory");
}

/* ---------- IDT / PIC ---------- */
struct idt_entry { uint16_t lo; uint16_t sel; uint8_t zero, flags; uint16_t hi; } __attribute__((packed));
static struct idt_entry idt[256];
static struct { uint16_t limit; uint32_t base; } __attribute__((packed)) idtp;
extern uint32_t isr_table[49];
static void (*irq_handlers[16])(struct regs *);

static void idt_set(int i, uint32_t h, uint8_t flags){
    idt[i].lo=h&0xFFFF; idt[i].hi=h>>16; idt[i].sel=0x08; idt[i].zero=0; idt[i].flags=flags;
}
static uint32_t irq_unhandled[16];
/* Installing a handler also unmasks the line: unused lines stay masked so a level-triggered device cannot cause an interrupt storm. */
void irq_install(int irq, void (*fn)(struct regs *)){
    irq_handlers[irq]=fn;
    if (irq<8) outb(0x21,inb(0x21)&~(1u<<irq)); else outb(0xA1,inb(0xA1)&~(1u<<(irq-8)));
}

void idt_init(void){
    outb(0x20,0x11); outb(0xA0,0x11);
    outb(0x21,32); outb(0xA1,40);
    outb(0x21,4); outb(0xA1,2);
    outb(0x21,1); outb(0xA1,1);
#if CONFIG_IRQ_MASK_UNUSED
    outb(0x21,0xFB); outb(0xA1,0xFF);              /* everything masked except the cascade (IRQ2); drivers unmask their own line */
#else
    outb(0x21,0x00); outb(0xA1,0x00);
#endif
    for (int i=0;i<48;i++) idt_set(i,isr_table[i],0x8E);
    idt_set(0x80,isr_table[48],0xEE);
    idtp.limit=sizeof idt-1; idtp.base=(uint32_t)idt;
    asm volatile("lidt %0"::"m"(idtp));
}

static const char *exc_names[] = {"Divide error","Debug","NMI","Breakpoint","Overflow","Bound range","Invalid opcode","No FPU",
 "Double fault","Coproc overrun","Invalid TSS","Segment not present","Stack fault","General protection","Page fault","Reserved",
 "FPU error","Alignment","Machine check","SIMD"};

void isr_handler(struct regs *r){
    if (r->int_no == 128){
        syscall_dispatch(r);
    } else if (r->int_no >= 32){
        int irq = r->int_no-32;
        if (irq==0 && lapic_mode) lapic_eoi();                       /* tick comes from the Local APIC, the 8259 is not involved */
        else {
            if (irq==7 || irq==15){                                  /* spurious interrupt? (not in the in-service register) */
                outb(irq==7?0x20:0xA0,0x0B);
                if (!(inb(irq==7?0x20:0xA0)&0x80)){ if (irq==15) outb(0x20,0x20); return; }
            }
            if (irq>=8) outb(0xA0,0x20);
            outb(0x20,0x20);
        }
        if (irq_handlers[irq]) irq_handlers[irq](r);
        else {
            if (!irq_unhandled[irq]++){ kprintf("[irq] unhandled IRQ %d - masking the line\n",irq); }
            if (irq<8) outb(0x21,inb(0x21)|(1u<<irq)); else outb(0xA1,inb(0xA1)|(1u<<(irq-8)));
        }
        if (irq==0 && ((r->cs&3)==3 || current==tasks[0])) schedule();
    } else {
        uint32_t cr2=0; asm volatile("mov %%cr2,%0":"=r"(cr2));
        if (r->int_no==2 || r->int_no==18) panic_regs(r->int_no==2?"NMI: hardware error or unknown reason":"Machine check exception",r);
        if ((r->cs&3)==3 && current && current->pid>0){
            kprintf("\x1b[1;31m[%s] pid %d: %s at eip=%p addr=%p -- killed\x1b[0m\n",
                    current->name, current->pid, r->int_no<20?exc_names[r->int_no]:"exception", r->eip, cr2);
            kprintf("    memory: %u MB free, mmap_top=%08x brk=%08x esp=%08x%s\n",(uint32_t)(pmm_free_count()/256),current->g->mmap_top,current->g->brk,r->useresp,
                    (r->int_no==14 && vmm_phys(current->pd,cr2)==0)?"  (the page at the fault address is not mapped)":"");
            klogf("[fault] %s pid %d eip=%08x addr=%08x err=%x mmap_top=%08x brk=%08x free=%uMB fb=%08x pitch=%u h=%u\n",current->name,current->pid,r->eip,cr2,r->err,current->g->mmap_top,current->g->brk,(uint32_t)(pmm_free_count()/256),fbi.phys,fbi.pitch,fbi.height);
            do_exit_sig(11);
        }
        { static char why[80];
          ksnprintf(why,sizeof why,"%s in kernel mode (exception %d)",r->int_no<20?exc_names[r->int_no]:"Unhandled exception",r->int_no);
          panic_regs(why,r); }
    }
    if ((r->cs&3)==3 && current){
        if (current->killed) do_exit_sig(current->kill_sig ? current->kill_sig : 9);
        signal_deliver(r);
    }
}

/* ---------- PIT ---------- */
volatile uint32_t ticks;
static void pit_irq(struct regs *r){
    ticks++; if(current) current->cpu_ticks++; acpi_tick(); if (ticks%500==0) loadavg_tick();
    if (lapic_mode){                                  /* legacy IRQs are not reaching us: poll the PS/2 controller every tick */
        if (irq_handlers[1]) irq_handlers[1](r);
        if (irq_handlers[12]) irq_handlers[12](r);
    }
}
void pit_init(int hz){
    uint32_t d=1193182/hz;
    outb(0x43,0x36); outb(0x40,d&0xFF); outb(0x40,d>>8);
    irq_install(0,pit_irq);
}

/* ---------- RTC ---------- */
static uint8_t cmos(uint8_t r){ outb(0x70,r); return inb(0x71); }
static int bcd(int v){ return (v&0x0F)+((v>>4)*10); }
uint32_t rtc_unix_time(void){
    while (cmos(0x0A)&0x80);
    int s=cmos(0), m=cmos(2), h=cmos(4), d=cmos(7), mo=cmos(8), y=cmos(9), b=cmos(0x0B);
    if (!(b&4)){ s=bcd(s); m=bcd(m); h=bcd(h&0x7F)|(h&0x80); d=bcd(d); mo=bcd(mo); y=bcd(y); }
    y+=2000;
    static const int cum[]={0,31,59,90,120,151,181,212,243,273,304,334};
    uint32_t days=(y-1970)*365+((y-1969)/4)-((y-1901)/100)+((y-1601)/400);
    days+=cum[mo-1]+d-1;
    if (mo>2 && ((y%4==0 && y%100!=0)||y%400==0)) days++;
    return days*86400+h*3600+m*60+s;
}
