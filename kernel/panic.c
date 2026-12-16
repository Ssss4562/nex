/* Kernel panic.
 *
 * A panic is the kernel giving up: something happened that it cannot recover from (an exception in kernel mode, a corrupted data
 * structure, the death of init, a BUG(), an explicit /proc/sysrq-trigger crash ...). It stops everything, takes over the screen,
 * prints what it knows and then either halts or reboots:
 *
 *   Kernel panic - not syncing: <reason>
 *   CPU 0  PID 17  Comm: python3   Nex 0.01 (built ...)
 *   EIP: 0008:[<00123456>] vfs_open+0x42/0x180    EFLAGS: 00010046
 *   EAX ... EDI ... CR0 CR2 CR3 CR4, the top of the stack
 *   Call Trace:  [<...>] function+offset/size
 *   tasks, memory, the last kernel messages
 *   ---[ end Kernel panic - not syncing: <reason> ]---
 *
 * Boot parameter  panic=N   N > 0: reboot after N seconds, N < 0: reboot at once, 0 (default): halt until reset.
 * Function names come from the tiny kallsyms table (tools/mkksyms.py) that the second link pass adds to the image. */
#include "kernel.h"
#include <stdarg.h>

extern char _text_start[], _etext[];
extern const uint32_t ksym_count __attribute__((weak));
extern const uint32_t ksym_addr[] __attribute__((weak));
extern const uint32_t ksym_off[] __attribute__((weak));
extern const char ksym_names[] __attribute__((weak));

static volatile int panicking;
static uint32_t klog_mark;                         /* end of the log before the panic text started */
int panic_count;                                   /* how many times this boot did we get here (second panic while panicking = just halt) */

static int is_text(uint32_t a){ return a>=(uint32_t)_text_start && a<(uint32_t)_etext; }

/* address -> "name+0xoff/0xsize"; returns 0 when there is no table or the address is not kernel code */
static int sym_lookup(uint32_t a, const char **name, uint32_t *off, uint32_t *size){
    if (!&ksym_count || !ksym_count || !is_text(a)) return 0;
    uint32_t lo=0, hi=ksym_count;                  /* last symbol whose address is <= a */
    while (hi-lo>1){ uint32_t mid=(lo+hi)/2; if (ksym_addr[mid]<=a) lo=mid; else hi=mid; }
    if (ksym_addr[lo]>a) return 0;
    *name=ksym_names+ksym_off[lo]; *off=a-ksym_addr[lo];
    *size=(lo+1<ksym_count?ksym_addr[lo+1]:(uint32_t)_etext)-ksym_addr[lo];
    return 1;
}
static void print_sym(uint32_t a){
    const char *n; uint32_t off, sz;
    if (sym_lookup(a,&n,&off,&sz)) kprintf("[<%08x>] %s+0x%x/0x%x",a,n,off,sz);
    else kprintf("[<%08x>]",a);
}

/* a word on the stack looks like a return address if it points into kernel code right after a call instruction */
static int looks_like_return(uint32_t a){
    if (!is_text(a) || a<(uint32_t)_text_start+8) return 0;
    const uint8_t *p=(const uint8_t*)a;
    if (p[-5]==0xE8) return 1;                                   /* call rel32 */
    if (p[-2]==0xFF && (p[-1]&0x38)==0x10) return 1;             /* call *reg / call *(reg) */
    if (p[-3]==0xFF && (p[-2]&0x38)==0x10) return 1;             /* call *disp8(reg) */
    if (p[-6]==0xFF && (p[-5]&0x38)==0x10) return 1;             /* call *disp32(reg) / *abs */
    return 0;
}
static void backtrace(uint32_t sp){
    uint32_t lim=sp+2048;
    if (current && current->kstack){ uint32_t ks=(uint32_t)current->kstack, ke=ks+KSTACK; if (sp>=ks && sp<ke && lim>ke) lim=ke; }
    kprintf("Call Trace:\n");
    int n=0;
    for (uint32_t p=sp & ~3u; p+4<=lim && n<24; p+=4){
        uint32_t w=*(volatile uint32_t*)p;
        if (looks_like_return(w)){ kprintf(" "); print_sym(w); kprintf("\n"); n++; }
    }
    if (!n) kprintf(" (no kernel return addresses found on the stack)\n");
}

/* busy wait using the PIT (interrupts are off); ~1 ms resolution, no dependence on ticks */
static void panic_delay_ms(uint32_t ms){
    const uint32_t reload=1193182/100;                            /* pit_init(100) */
    while (ms--){
        uint32_t acc=0, last;
        outb(0x43,0x00); last=inb(0x40); last|=(uint32_t)inb(0x40)<<8;
        while (acc<1193){
            outb(0x43,0x00); uint32_t t=inb(0x40); t|=(uint32_t)inb(0x40)<<8;
            acc+=(last+reload-t)%reload; last=t;
        }
    }
}

static void last_messages(int lines){
    char b[1600]; uint32_t end=klog_mark, pos=end>sizeof b?end-(uint32_t)sizeof b:0;
    if (pos<klog_oldest()) pos=klog_oldest();
    int n=klog_tail(&pos,b,(int)sizeof b); if (n<=0) return;
    if (pos>end) n-=(int)(pos-end);                                   /* drop what was logged after the panic started */
    if (n<=0) return;
    int start=n, seen=0;
    while (start>0 && seen<=lines){ start--; if (b[start]=='\n' && start<n-1) seen++; }
    if (seen>lines) start++;
    kprintf("Last kernel messages:\n");
    for (int i=start;i<n;i++) console_putc(b[i]);
    if (b[n-1]!='\n') kprintf("\n");
}

static void panic_report(const char *msg, struct regs *r){
    uint32_t cr0,cr2,cr3,cr4; asm volatile("mov %%cr0,%0; mov %%cr2,%1; mov %%cr3,%2; mov %%cr4,%3":"=r"(cr0),"=r"(cr2),"=r"(cr3),"=r"(cr4));
    /* take the screen: leave X, show VT1, red background */
    if (console_graphics()) console_set_graphics(0);
    console_vt_switch(0);
    kprintf("\x1b[0;1;37;41m\x1b[2J\x1b[H");
    kprintf("Kernel panic - not syncing: %s\n\n",msg);
    kprintf("CPU: 0  PID: %d  Comm: %s  Uptime: %u.%02u s  Nex 0.01 (built %s %s)\n",
            current?current->pid:0, current?current->name:"?", ticks/100, ticks%100, __DATE__, __TIME__);
    uint32_t sp;
    if (r){
        sp=(r->cs&3)?r->useresp:(uint32_t)&r->useresp;            /* a ring-0 exception does not push ss:esp */
        kprintf("%s: error code %x  at %04x:",r->int_no<20?"Exception":"Trap",r->err,r->cs);
        print_sym(r->eip); kprintf("   EFLAGS: %08x\n",r->eflags);
        if ((r->cs&3)==0 && r->int_no==14) kprintf("Unable to handle kernel %s at address %08x\n",(r->err&1)?"paging request":"NULL pointer dereference or unmapped address",cr2);
        kprintf("EAX: %08x EBX: %08x ECX: %08x EDX: %08x\nESI: %08x EDI: %08x EBP: %08x ESP: %08x\n",r->eax,r->ebx,r->ecx,r->edx,r->esi,r->edi,r->ebp,sp);
        kprintf(" DS: %04x  ES: %04x  FS: %04x  GS: %04x\n",r->ds,r->es,r->fs,r->gs);
    } else {
        uint32_t ebp,esp; asm volatile("mov %%ebp,%0; mov %%esp,%1":"=r"(ebp),"=r"(esp)); sp=esp;
        kprintf("Called from "); print_sym((uint32_t)__builtin_return_address(0)); kprintf("   ESP: %08x EBP: %08x\n",esp,ebp);
    }
    kprintf("CR0: %08x CR2: %08x CR3: %08x CR4: %08x\n\n",cr0,cr2,cr3,cr4);
    kprintf("Stack:");
    for (int i=0;i<8;i++) kprintf(" %08x",*(volatile uint32_t*)(sp+4*i));
    kprintf("\n");
    backtrace(sp);
    kprintf("\nMemory: %u MB free of %u MB   Tasks:",(uint32_t)(pmm_free_count()/256),(uint32_t)(pmm_total_count()/256));
    int shown=0;
    for (int i=0;i<NTASK && shown<6;i++){ struct task *t=tasks[i]; if (t && t->pid==t->tgid && t->state!=T_ZOMBIE){ kprintf(" %d:%s",t->pid,t->name); shown++; } }
    kprintf("\n\n");
    last_messages(6);
    kprintf("\n---[ end Kernel panic - not syncing: %s ]---\n",msg);
}

static void panic_finish(void){
    long t=cmdline_int("panic",0);
    if (t){
        if (t>0){
            kprintf("Rebooting in %ld second%s ",t,t==1?"":"s");
            for (long i=0;i<t;i++){ panic_delay_ms(1000); kprintf("."); }
            kprintf(" now\n");
        }
        acpi_reboot();                                               /* returns only if no reset method worked */
    } else kprintf("System halted. Reset or power-cycle the machine (boot with panic=10 to reboot automatically).\n");
    for (;;) asm volatile("cli; hlt");
}

void panic_regs(const char *msg, struct regs *r){
    asm volatile("cli");
    if (panicking){ for (;;) asm volatile("cli; hlt"); }            /* a panic inside the panic code: nothing sensible left to do */
    panicking=1; panic_count++; klog_mark=klog_total;
    klogf("Kernel panic - not syncing: %s\n",msg);
    panic_report(msg,r);
    panic_finish();
    __builtin_unreachable();
}
void panic(const char *msg){ panic_regs(msg,NULL); }
void panicf(const char *fmt, ...){
    char b[160]; va_list ap; va_start(ap,fmt); kvsnprintf(b,sizeof b,fmt,ap); va_end(ap);
    panic_regs(b,NULL);
}
int kernel_panicking(void){ return panicking; }

/* /proc/sysrq-trigger (root only): c = crash the kernel (touch unmapped memory in ring 0), p = plain panic, b = reboot now, o = power off, w = dump tasks */
void sysrq_trigger(char k){
    switch (k){
    case 'c': klogf("sysrq: triggering a crash\n"); *(volatile uint32_t*)0xDEAD0000u=1; break;
    case 'p': panic("sysrq triggered panic"); break;
    case 'b': klogf("sysrq: rebooting\n"); acpi_reboot(); break;
    case 'o': klogf("sysrq: power off\n"); acpi_poweroff(); break;
    case 'w': klogf("sysrq: tasks\n"); for (int i=0;i<NTASK;i++){ struct task *t=tasks[i]; if (t) klogf("  pid %d tgid %d state %d %s\n",t->pid,t->tgid,t->state,t->name); } break;
    default: klogf("sysrq: unknown key '%c'\n",k);
    }
}
