/* Nex x86_64 bring-up kernel: long mode, serial + VGA console, multiboot info, CPUID, IDT, PIC, PIT timer, PCI scan.
   This is the first milestone of the x86_64 port: processes, VFS, networking and the userland are NOT ported yet. */
#include <stdint.h>
#include <stddef.h>
#include <stdarg.h>
#include "generated/autoconf.h"

int kprintf(const char *f, ...);

static inline void outb(uint16_t p, uint8_t v){ asm volatile("outb %0,%1"::"a"(v),"Nd"(p)); }
static inline uint8_t inb(uint16_t p){ uint8_t v; asm volatile("inb %1,%0":"=a"(v):"Nd"(p)); return v; }
static inline void outl(uint16_t p, uint32_t v){ asm volatile("outl %0,%1"::"a"(v),"Nd"(p)); }
static inline uint32_t inl(uint16_t p){ uint32_t v; asm volatile("inl %1,%0":"=a"(v):"Nd"(p)); return v; }

/* ------------------------------------------------------------ console */
#define COM1 0x3F8
static volatile uint16_t *const vga=(volatile uint16_t*)0xB8000;
static int vx, vy;
static void serial_init(void){
    outb(COM1+1,0); outb(COM1+3,0x80); outb(COM1,1); outb(COM1+1,0); outb(COM1+3,3); outb(COM1+2,0xC7); outb(COM1+4,0x0B);
}
static void vga_put(char c){
    if (c=='\n'){ vx=0; vy++; }
    else if (c=='\r') vx=0;
    else if (c=='\b'){ if (vx) vx--; }
    else { vga[vy*80+vx]=(uint16_t)(0x0700|(uint8_t)c); if (++vx==80){ vx=0; vy++; } }
    if (vy==25){
        for (int i=0;i<24*80;i++) vga[i]=vga[i+80];
        for (int i=24*80;i<25*80;i++) vga[i]=0x0720;
        vy=24;
    }
}
void kputc(char c){
#if CONFIG_X64_SERIAL
    if (c=='\n') {
        while (!(inb(COM1+5)&0x20)) { }
        outb(COM1,'\r');
    }
    while (!(inb(COM1+5)&0x20)) { }
    outb(COM1,(uint8_t)c);
#endif
#if CONFIG_X64_VGA
    vga_put(c);
#endif
}

/* ------------------------------------------------------------ multiboot info */
struct mbi { uint32_t flags, mem_lower, mem_upper, boot_dev, cmdline, mods_count, mods_addr, syms[4], mmap_len, mmap_addr,
             drives_len, drives_addr, cfg_table, loader_name, apm_table; } __attribute__((packed));
struct mmap_ent { uint32_t size; uint64_t base, len; uint32_t type; } __attribute__((packed));
static const char *mm_type(uint32_t t){ return t==1?"usable":t==2?"reserved":t==3?"ACPI reclaimable":t==4?"ACPI NVS":t==5?"bad":"?"; }

static uint64_t usable_bytes;
static void mbi_log(uint32_t magic, uint64_t addr){
    if (magic!=0x2BADB002){ kprintf("[boot] not booted by a multiboot loader (magic %08x)\n",magic); return; }
    struct mbi *m=(struct mbi*)addr;
    kprintf("[boot] multiboot info at %p, flags %08x\n",m,m->flags);
    if (m->flags&(1u<<9)) kprintf("[boot] loader: %s\n",(char*)(uintptr_t)m->loader_name);
    if (m->flags&4) kprintf("[boot] command line: \"%s\" (built-in: \"%s\")\n",(char*)(uintptr_t)m->cmdline,CONFIG_CMDLINE);
    if (m->flags&1) kprintf("[boot] BIOS memory: %u KB lower, %u KB upper\n",m->mem_lower,m->mem_upper);
    if (m->flags&(1u<<6)){
        kprintf("[e820] BIOS memory map:\n");
        uint64_t p=m->mmap_addr, e=p+m->mmap_len;
        while (p<e){ struct mmap_ent *x=(struct mmap_ent*)p;
            kprintf("[e820]   %016llx - %016llx  %s\n",(unsigned long long)x->base,(unsigned long long)(x->base+x->len-1),mm_type(x->type));
            if (x->type==1) usable_bytes+=x->len;
            p+=x->size+4; }
        kprintf("[e820] usable RAM: %llu MB\n",(unsigned long long)(usable_bytes>>20));
    }
}

/* ------------------------------------------------------------ CPUID */
static void cpuid(uint32_t leaf, uint32_t sub, uint32_t *a, uint32_t *b, uint32_t *c, uint32_t *d){
    asm volatile("cpuid":"=a"(*a),"=b"(*b),"=c"(*c),"=d"(*d):"a"(leaf),"c"(sub));
}
static void cpu_log(void){
    uint32_t a,b,c,d; char v[13];
    cpuid(0,0,&a,&b,&c,&d); *(uint32_t*)v=b; *(uint32_t*)(v+4)=d; *(uint32_t*)(v+8)=c; v[12]=0;
    uint32_t maxl=a; char brand[49]; for (int i=0;i<49;i++) brand[i]=0;
    cpuid(0x80000000,0,&a,&b,&c,&d);
    if (a>=0x80000004) for (int i=0;i<3;i++){ cpuid(0x80000002+i,0,(uint32_t*)(brand+16*i),(uint32_t*)(brand+16*i+4),(uint32_t*)(brand+16*i+8),(uint32_t*)(brand+16*i+12)); }
    char *bp=brand; while (*bp==' ') bp++;
    kprintf("[cpu] vendor %s, brand \"%s\"\n",v,bp);
    cpuid(1,0,&a,&b,&c,&d);
    uint32_t fam=(a>>8)&15, mod=(a>>4)&15; if (fam==15) fam+=(a>>20)&0xFF; if (fam==6||fam==15) mod|=((a>>16)&15)<<4;
    kprintf("[cpu] family %u model %u stepping %u, apic id %u (max cpuid leaf %u)\n",fam,mod,a&15,b>>24,maxl);
    kprintf("[cpu] features:%s%s%s%s%s%s%s%s%s\n",(d&(1<<0))?" fpu":"",(d&(1<<4))?" tsc":"",(d&(1<<5))?" msr":"",(d&(1<<6))?" pae":"",(d&(1<<9))?" apic":"",
            (d&(1<<25))?" sse":"",(d&(1<<26))?" sse2":"",(c&(1<<0))?" sse3":"",(c&(1<<28))?" avx":"");
    cpuid(0x80000001,0,&a,&b,&c,&d);
    kprintf("[cpu] long mode %s, NX %s, 1GB pages %s, RDTSCP %s\n",(d&(1<<29))?"yes":"NO",(d&(1<<20))?"yes":"no",(d&(1<<26))?"yes":"no",(d&(1<<27))?"yes":"no");
}

/* ------------------------------------------------------------ IDT, PIC, PIT */
struct idt_ent { uint16_t lo, sel; uint8_t ist, attr; uint16_t mid; uint32_t hi, zero; } __attribute__((packed));
struct idt_ptr { uint16_t lim; uint64_t base; } __attribute__((packed));
static struct idt_ent idt[256];
extern uint64_t isr_table[];
struct frame { uint64_t r15,r14,r13,r12,r11,r10,r9,r8,rbp,rdi,rsi,rdx,rcx,rbx,rax, vec, err, rip, cs, rflags, rsp, ss; };

static volatile uint64_t ticks;
static const char *exc_name[]={"divide error","debug","NMI","breakpoint","overflow","bound range","invalid opcode","device not available","double fault","coprocessor segment","invalid TSS","segment not present","stack fault","general protection","page fault","reserved","x87 FP","alignment check","machine check","SIMD FP"};

void isr_dispatch(struct frame *f){
    if (f->vec<32){
        uint64_t cr2=0; asm volatile("mov %%cr2,%0":"=r"(cr2));
        kprintf("\n*** CPU EXCEPTION %llu (%s) err=%llx rip=%016llx rsp=%016llx cr2=%016llx\n",(unsigned long long)f->vec,f->vec<20?exc_name[f->vec]:"?",
                (unsigned long long)f->err,(unsigned long long)f->rip,(unsigned long long)f->rsp,(unsigned long long)cr2);
        for (;;) asm volatile("cli; hlt");
    }
    if (f->vec==32) ticks++;
    if (f->vec==33){ uint8_t sc=inb(0x60); if (!(sc&0x80)) kprintf("[kbd] scancode %02x\n",sc); }
    if (f->vec>=40) outb(0xA0,0x20);
    outb(0x20,0x20);
}
static void idt_init(void){
    for (int i=0;i<48;i++){ uint64_t h=isr_table[i];
        idt[i]=(struct idt_ent){ (uint16_t)h, 0x08, 0, 0x8E, (uint16_t)(h>>16), (uint32_t)(h>>32), 0 }; }
    struct idt_ptr p={sizeof idt-1,(uint64_t)idt}; asm volatile("lidt %0"::"m"(p));
}
static void pic_init(void){
    outb(0x20,0x11); outb(0xA0,0x11); outb(0x21,32); outb(0xA1,40); outb(0x21,4); outb(0xA1,2); outb(0x21,1); outb(0xA1,1);
    outb(0x21,0xFC); outb(0xA1,0xFF);                  /* unmask IRQ0 (timer) and IRQ1 (keyboard) */
}
static void pit_init(int hz){ uint32_t d=1193182/hz; outb(0x43,0x36); outb(0x40,d&0xFF); outb(0x40,d>>8); }

/* ------------------------------------------------------------ PCI */
#if CONFIG_X64_PCI_SCAN
static uint32_t pci_r(int b,int d,int f,int o){ outl(0xCF8,0x80000000u|((uint32_t)b<<16)|(d<<11)|(f<<8)|(o&0xFC)); return inl(0xCFC); }
static const char *pci_class(uint32_t cl){
    switch (cl>>24){ case 1: return "storage"; case 2: return "network"; case 3: return "display"; case 4: return "multimedia"; case 6: return "bridge";
        case 0xC: return ((cl>>16)&0xFF)==3?"USB":"serial bus"; case 0xD: return "wireless"; default: return "device"; }
}
static void pci_scan(void){
    int n=0;
    for (int b=0;b<256;b++) for (int d=0;d<32;d++){
        if ((pci_r(b,d,0,0)&0xFFFF)==0xFFFF) continue;
        int mf=(pci_r(b,d,0,0xC)>>16)&0x80;
        for (int f=0;f<(mf?8:1);f++){ uint32_t id=pci_r(b,d,f,0); if ((id&0xFFFF)==0xFFFF) continue; uint32_t cl=pci_r(b,d,f,8);
            kprintf("[pci] %02x:%02x.%d %04x:%04x %s controller/device (class %06x)\n",b,d,f,id&0xFFFF,id>>16,pci_class(cl),cl>>8); n++; }
    }
    kprintf("[pci] %d functions found\n",n);
}
#endif

void kmain(uint32_t magic, uint64_t mbi_addr){
    serial_init();
    for (int i=0;i<80*25;i++) vga[i]=0x0720;
    kprintf("\nNex " CONFIG_VERSION "  x86_64 (long mode) bring-up kernel  (built " __DATE__ " " __TIME__ ")\n");
    kprintf("[boot] 64-bit mode active, identity-mapped 4 GB with 2 MB pages, stack %p\n",&magic);
    mbi_log(magic,mbi_addr);
    cpu_log();
    idt_init(); pic_init(); pit_init(CONFIG_X64_TIMER_HZ);
    kprintf("[idt] 48 vectors installed; [pic] remapped to 32..47; [pit] %d Hz on IRQ0\n",CONFIG_X64_TIMER_HZ);
#if CONFIG_X64_PCI_SCAN
    pci_scan();
#endif
    asm volatile("sti");
    kprintf("[boot] interrupts on; kernel idle loop (this milestone has no userland yet)\n");
    uint64_t last=0; int secs=0;
    for (;;){
        asm volatile("hlt");
        if (ticks-last>=(uint64_t)CONFIG_X64_TIMER_HZ){ last+=CONFIG_X64_TIMER_HZ; secs++; if (secs<=5) kprintf("[time] uptime %d s (ticks %llu)\n",secs,(unsigned long long)ticks); if (secs==5) kprintf("[boot] NEX-X64-OK\n"); }
    }
}
