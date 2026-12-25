#include "kernel.h"

void sleep_ticks(uint32_t n);
struct mbi { uint32_t flags, mem_lower, mem_upper, boot_dev, cmdline, mods_count, mods_addr;
    uint32_t syms[4], mmap_len, mmap_addr, drives_len, drives_addr, cfg_table, loader_name, apm_table,
             vbe_ctrl, vbe_mode_info;
    uint16_t vbe_mode, vbe_seg, vbe_off, vbe_len;
    uint32_t fb_lo, fb_hi, fb_pitch, fb_w, fb_h; uint8_t fb_bpp, fb_type; };
struct mod { uint32_t start, end, cmd, pad; };
extern uint32_t _kernel_end;
extern uint32_t boot_time;
void net_init(void);
void audio_init(void);
void klogdev_init(void);

void acpica_init(void);
uint32_t rtc_unix_time(void);
static void init_main(void){
    struct file *f;
    if (vfs_open("/dev/console",O_RDWR,&f)==0){
        current->g->fds[0]=f; file_get(f); current->g->fds[1]=f; file_get(f); current->g->fds[2]=f;
    }
    current->g->cwd=vfs_lookup("/root",NULL);
    acpica_init();                                  /* AML interpreter: needs the scheduler and timer, so it runs here */
    klogf("[init] kernel init thread running, executing /sbin/init\n");
    static char store[400], ipath[96]; static char *argv[16], *envp[24];
    int argc=1, envc=0;
    static char *defenv[]={"PATH=/bin:/sbin:/usr/bin:/usr/sbin","HOME=/root","TERM=linux","USER=root","SHELL=/bin/sh"};
    for (unsigned i=0;i<sizeof defenv/sizeof *defenv;i++) envp[envc++]=defenv[i];
    if (!cmdline_get("init",ipath,sizeof ipath) || !ipath[0]) strcpy(ipath,"/sbin/init");     /* init=/path on the command line */
    argv[0]=ipath;
    cmdline_init_args(store,sizeof store,argv,&argc,16,envp,&envc,24);
    int e=do_execve(ipath,argv,envp,NULL);
    if (e && !strcmp(ipath,"/sbin/init")) { strcpy(ipath,"/bin/init"); e=do_execve("/bin/init",argv,envp,NULL); }
    kprintf("\x1b[1;31mFATAL: cannot exec /bin/init (%d)\x1b[0m\n",e);
    for(;;) asm volatile("hlt");
}

extern char _binary_build_initrd_img_start[] __attribute__((weak));
extern char _binary_build_initrd_img_end[] __attribute__((weak));
struct mmap_ent { uint32_t size, base_lo, base_hi, len_lo, len_hi, type; } __attribute__((packed));
static int has_opt1(const char *cmd, const char *opt){ (void)cmd; return cmdline_has(opt); }   /* all command line queries go through cmdline.c */
static void cpu_log(void){
    uint32_t a,b,c,d,mx; char v[13];
    asm volatile("cpuid":"=a"(mx),"=b"(b),"=c"(c),"=d"(d):"a"(0));
    memcpy(v,&b,4); memcpy(v+4,&d,4); memcpy(v+8,&c,4); v[12]=0;
    char model[49]; memset(model,0,sizeof model);
    asm volatile("cpuid":"=a"(a):"a"(0x80000000):"ebx","ecx","edx");
    if (a>=0x80000004){ for (int i=0;i<3;i++){ uint32_t r[4]; asm volatile("cpuid":"=a"(r[0]),"=b"(r[1]),"=c"(r[2]),"=d"(r[3]):"a"(0x80000002+i)); memcpy(model+16*i,r,16); } }
    char *mp=model; while (*mp==' ') mp++;
    klogf("[cpu] vendor %s, brand \"%s\", max cpuid leaf %u\n",v,*mp?mp:"(none)",mx);
    if (mx>=1){
        asm volatile("cpuid":"=a"(a),"=b"(b),"=c"(c),"=d"(d):"a"(1));
        uint32_t fam=(a>>8)&15, mod=(a>>4)&15; if (fam==15) fam+=(a>>20)&0xFF; if (fam==6||fam==15) mod|=((a>>16)&15)<<4;
        klogf("[cpu] family %u model %u stepping %u, apic id %u, %u logical cpu(s) reported\n",fam,mod,a&15,b>>24,(b>>16)&0xFF);
        char fl[200]; int p=0;
        static const struct { int reg; int bit; const char *n; } F[]={
            {0,0,"fpu"},{0,3,"pse"},{0,4,"tsc"},{0,5,"msr"},{0,6,"pae"},{0,8,"cx8"},{0,9,"apic"},{0,15,"cmov"},{0,23,"mmx"},{0,24,"fxsr"},{0,25,"sse"},{0,26,"sse2"},
            {1,0,"sse3"},{1,9,"ssse3"},{1,19,"sse4.1"},{1,20,"sse4.2"},{1,28,"avx"},{1,5,"vmx"},{1,31,"hypervisor"}};
        for (unsigned i=0;i<sizeof F/sizeof F[0];i++){ uint32_t r=F[i].reg?c:d; if (r&(1u<<F[i].bit)) p+=ksnprintf(fl+p,sizeof fl-p,"%s ",F[i].n); }
        klogf("[cpu] features: %s\n",fl);
    }
}
void acpi_add_range(uint32_t base, uint32_t len);
static const char *mm_type(uint32_t t){ return t==1?"usable":t==2?"reserved":t==3?"ACPI reclaimable":t==4?"ACPI NVS":t==5?"bad":"?"; }
static void mbi_log(uint32_t magic, struct mbi *mbi){
    if (magic!=0x2BADB002){ klogf("[boot] not booted by a multiboot loader (magic %08x)\n",magic); return; }
    klogf("[boot] multiboot info at %p, flags %08x\n",mbi,mbi->flags);
    if (mbi->flags&(1u<<9)) klogf("[boot] loader: %s\n",(char*)mbi->loader_name);
    if (mbi->flags&4) klogf("[boot] kernel command line: \"%s\"\n",(char*)mbi->cmdline);
    if (mbi->flags&1) klogf("[boot] BIOS memory: %u KB lower, %u KB upper\n",mbi->mem_lower,mbi->mem_upper);
    if (mbi->flags&(1u<<6)){
        klogf("[e820] BIOS memory map:\n");
        uint32_t p=mbi->mmap_addr, e=p+mbi->mmap_len; uint32_t usable=0;
        while (p<e){ struct mmap_ent *x=(struct mmap_ent*)p;
            klogf("[e820]   %08x%08x - %08x%08x  %s\n",x->base_hi,x->base_lo,
                  x->base_lo+x->len_lo-1<x->base_lo?x->base_hi+x->len_hi+1:x->base_hi+x->len_hi,x->base_lo+x->len_lo-1,mm_type(x->type));
            if (x->type==1 && !x->len_hi) usable+=x->len_lo>>10;
            p+=x->size+4; }
        klogf("[e820] usable below 4GB: %u KB\n",usable);
    }
}
/* option present in the boot loader's command line or in the built-in CONFIG_CMDLINE */
static int has_opt(const char *cmd, const char *opt){ (void)cmd; return cmdline_has(opt); }
void kmain(uint32_t magic, struct mbi *mbi){
    serial_init();
    cmdline_init((magic==0x2BADB002 && (mbi->flags&4)) ? (const char*)mbi->cmdline : NULL);
    uint32_t top=64u<<20;
    if (magic==0x2BADB002 && (mbi->flags&1)) top=0x100000+mbi->mem_upper*1024;
    /* The memory map (BIOS e820 or the UEFI map as converted by GRUB) is authoritative: under UEFI "mem_upper" only covers the
       first contiguous block (e.g. 7 MB), so take the end of the highest usable region below 4 GB instead. */
    int have_map=0;
    if (magic==0x2BADB002 && (mbi->flags&(1u<<6)) && mbi->mmap_len){
        uint32_t p=mbi->mmap_addr, e=p+mbi->mmap_len, hi=0;
        while (p<e){ struct mmap_ent *x=(struct mmap_ent*)p;
            if (x->type==1 && !x->base_hi && !x->len_hi && x->base_lo+x->len_lo>x->base_lo && x->base_lo+x->len_lo>hi) hi=x->base_lo+x->len_lo;
            else if (x->type==1 && !x->base_hi && !x->len_hi && x->base_lo+x->len_lo<x->base_lo) hi=0xFFFFF000u;
            p+=x->size+4; }
        if (hi>=0x400000u){ top=hi; have_map=1; }
    }
    uint32_t fulltop=top;                            /* all RAM the loader reported (up to ~4 GB); only the first 1 GB is identity-mapped */
    if (top>0x40000000u) top=0x40000000u;
    gdt_init(); idt_init();
    pci_probe();                                   /* all buses; needed before paging to map NIC/GPU windows */
    nic_mmio_hints();
    lapic_early();
    if (magic==0x2BADB002 && (mbi->flags&4) && has_opt1((char*)mbi->cmdline,"fbmove")){   /* debug: put the VGA BAR0 at 0xB0000000 (inside the user address range) like many real machines */
        for (int i=0;i<pci_ndevs;i++){ struct pcidev *p=&pci_devs[i]; if ((p->cls>>24)==3 && p->hdr==0 && !(p->bar[0]&1)){
            uint32_t c=pci_read(p->bus,p->dev,p->fn,4); pci_write(p->bus,p->dev,p->fn,4,c&~7u);
            pci_write(p->bus,p->dev,p->fn,0x10,0xB0000000u|(p->bar[0]&0xF)); pci_write(p->bus,p->dev,p->fn,4,c);
            p->bar[0]=pci_read(p->bus,p->dev,p->fn,0x10); break; } }
    }
    pmm_init(fulltop);
    { uint32_t freemb=(uint32_t)(pmm_free_count()/256);
      if (freemb<56) klogf("[mem] WARNING: only %u MB of RAM are left for programs after the kernel and the initrd; the X11 desktop needs about 64 MB (give the machine 256 MB or more)\n",freemb); }
    if (have_map){ uint32_t q=mbi->mmap_addr, qe=q+mbi->mmap_len; while (q<qe){ struct mmap_ent *x=(struct mmap_ent*)q; q+=x->size+4; if ((x->type==3||x->type==4) && !x->base_hi && !x->len_hi) acpi_add_range(x->base_lo,x->len_lo); } }
    if (have_map){      /* holes between usable regions (firmware, ACPI, MMIO) must never be handed out */
        uint32_t cur=0x100000, p=mbi->mmap_addr, e=p+mbi->mmap_len;
        while (p<e){ struct mmap_ent *x=(struct mmap_ent*)p; p+=x->size+4;
            if (x->type!=1 || x->base_hi || x->len_hi || x->base_lo<0x100000) continue;
            if (x->base_lo>cur) pmm_reserve(cur,x->base_lo);
            if (x->base_lo+x->len_lo>cur) cur=x->base_lo+x->len_lo; }
    }
    pmm_reserve(0x100000,((uint32_t)&_kernel_end));
    uint32_t mstart=0, mend=0;
    if (magic==0x2BADB002 && (mbi->flags&8) && mbi->mods_count){
        struct mod *m=(struct mod*)mbi->mods_addr; mstart=m->start; mend=m->end;
        pmm_reserve(mstart,mend);
        pmm_reserve(mbi->mods_addr,mbi->mods_addr+mbi->mods_count*16);
        if (m->cmd) pmm_reserve(m->cmd,m->cmd+256);
        if (mstart>=top) vmm_ram_hint[0]=mstart, vmm_ram_hint[1]=mend-1;
    }
    if (magic==0x2BADB002){                          /* GRUB's own bookkeeping must survive until we are done with it */
        pmm_reserve((uint32_t)mbi,(uint32_t)mbi+sizeof *mbi);
        if (mbi->flags&4) pmm_reserve(mbi->cmdline,mbi->cmdline+256);
        if (mbi->flags&(1u<<9)) pmm_reserve(mbi->loader_name,mbi->loader_name+64);
        if (mbi->flags&(1u<<6)) pmm_reserve(mbi->mmap_addr,mbi->mmap_addr+mbi->mmap_len);
    }
    /* initrd files stay in the initrd memory (see vfs.c); the heap holds only data written at run time. */
    uint32_t need = (mend>mstart) ? (24u<<20) : 0;     /* rootfs files are used in place (XIP), so the heap only holds runtime data */
    uint32_t hcap = (uint32_t)CONFIG_HEAP_MAX_MB<<20; if (hcap<need) hcap=need;
    uint32_t hsz=top/3; if (hsz<need) hsz=need; if (hsz>hcap) hsz=hcap;
    if (hsz>top-(top>>2)) { hsz=top-(top>>2); klogf("[mem] WARNING: %u MB RAM is too little for this initrd (%u KB): the heap is capped at %u MB, expect out-of-memory errors\n",top>>20,(mend-mstart)>>10,hsz>>20); }
    uint32_t hb=pmm_alloc_range(hsz/PAGE_SIZE);
    if (!hb) { klogf("[mem] ERROR: cannot allocate a %u MB kernel heap (%u MB RAM, initrd %u KB): this image needs at least ~96 MB RAM (256 MB for the X11 desktop); falling back to 8 MB\n",hsz>>20,top>>20,(mend-mstart)>>10); hsz=8u<<20; hb=pmm_alloc_range(hsz/PAGE_SIZE); }
    heap_init(hb,hsz);
    int nofb=has_opt1(CONFIG_CMDLINE,"nofb") || (magic==0x2BADB002 && (mbi->flags&4) && has_opt((char*)mbi->cmdline,"nofb"));
    uint32_t fbbar=0; pci_find(3,0,&fbbar); fbbar&=~0xFu;
    uint32_t mfb=0, mpitch=0, mw=0, mh=0, mbpp=0;
    if (!nofb && magic==0x2BADB002 && (mbi->flags&(1u<<12)) && mbi->fb_type==1 && mbi->fb_hi==0){
        mfb=mbi->fb_lo; mpitch=mbi->fb_pitch; mw=mbi->fb_w; mh=mbi->fb_h; mbpp=mbi->fb_bpp;
        if (mfb>=0x100000u*64) fbbar=mfb&~0x3FFFFFu;
    }
    vmm_init(top,fbbar);
    int fbok=nofb?-1:fb_init(mfb,mpitch,mw,mh,mbpp);
    if (nofb) fb_disable();
    console_init();
    gpu_init((magic==0x2BADB002 && (mbi->flags&4)) ? (const char*)mbi->cmdline : CONFIG_CMDLINE);
    kprintf("\x1b[1;36mNex " CONFIG_VERSION "\x1b[0m  i386 Unix-like kernel  (built " __DATE__ " " __TIME__ ")\n");
    klogf("[boot] kernel image: %p - %p (%u KB), stack/GDT/IDT/PIC remapped to vectors 32-47 done\n",(void*)0x100000,&_kernel_end,((uint32_t)&_kernel_end-0x100000)>>10);
#if CONFIG_VERBOSE_BOOT
    mbi_log(magic,mbi);
    cpu_log();
#endif
    klogf("[mem] %u MB RAM used, kernel heap %u MB at %p, 4MB-page identity map, PSE on\n",top>>20,hsz>>20,(void*)hb);
    for (int k=0;k<16;k++) if (vmm_mmio_hint[k]) klogf("[mem] NIC MMIO window mapped uncached: %08x - %08x\n",vmm_mmio_hint[k]&~0x3FFFFFu,(vmm_mmio_hint[k]&~0x3FFFFFu)+0x3FFFFF);
    if (fbok<0) klogf("[fb ] no linear framebuffer%s: using %s VGA text console (80x25)\n",nofb?" (nofb option)":"", "legacy");
    else klogf("[fb ] %s %ux%ux32, pitch %u, phys %08x -> %ux%u text cells\n",fbok==1?"GRUB/VESA linear framebuffer":"Bochs VBE",fbi.width,fbi.height,fbi.pitch,fbi.phys,fbi.width/8,fbi.height/16);
#if CONFIG_VERBOSE_BOOT
    pci_scan();
#endif
    boot_time=rtc_unix_time();
    klogf("[rtc] wall clock %u (unix time)\n",boot_time);
    pit_init(100);
    if (has_opt(magic==0x2BADB002&&(mbi->flags&4)?(char*)mbi->cmdline:NULL,"irq0off")){ outb(0x21,inb(0x21)|1); klogf("[pit] debug option irq0off: IRQ0 masked on the 8259 (simulates machines where the timer interrupt never arrives)\n"); }
    klogf("[pit] 100 Hz timer on IRQ0\n");
    keyboard_init(); mouse_init();
    klogf("[kbd] PS/2 keyboard IRQ1, mouse IRQ12\n");
    vfs_init();
    klogf("[vfs] root filesystem initialised\n");
    ata_init();
    {
        int mod_ok=mend && (mend-mstart)>=8 && *(uint32_t*)mstart==0x4452584E;
        if (mend){
            uint32_t *w=(uint32_t*)mstart;
            klogf("[initrd] boot-loader module %08x-%08x (%u KB), first words %08x %08x %08x %08x -> %s\n",mstart,mend,(mend-mstart)>>10,w[0],w[1],w[2],w[3],mod_ok?"ok":"BAD (expected 4452584e)");
        } else klogf("[initrd] no boot-loader module\n");
        if (mod_ok) initrd_load(mstart,mend);
        else if ((uint32_t)_binary_build_initrd_img_start){
            uint32_t es=(uint32_t)_binary_build_initrd_img_start, ee=(uint32_t)_binary_build_initrd_img_end;
            klogf("[initrd] using the initrd embedded in the kernel image (%08x-%08x, %u KB)\n",es,ee,(ee-es)>>10);
            initrd_load(es,ee);
        } else klogf("[initrd] NO usable initrd: the system cannot start\n");
    }
    snapshot_restore();
    sched_init();
    klogf("[sched] round-robin scheduler up\n");
    task_kthread(init_main,"init");
    net_init();
    acpi_init();
    klogdev_init();
    audio_init();
#if CONFIG_USB_EHCI
    if ((magic==0x2BADB002 && (mbi->flags&4) && has_opt((char*)mbi->cmdline,"usb")) || has_opt1(CONFIG_CMDLINE,"usb")) usb_start();
    else klogf("[usb] driver not started (add the kernel option 'usb' - GRUB entry \"USB HID\" - to take USB controllers over from the BIOS)\n");
#endif
    klogf("[boot] enabling interrupts, starting /sbin/init\n");
    asm volatile("sti");
#if CONFIG_LAPIC_TIMER_FALLBACK
    /* quiet on success: a working PIT tick is the expected case, and the probe can
       still be waiting when the shell prompt is already up */
    if (!irq0_alive(300)) {
        klogf("[irq] WARNING: no timer interrupt from the 8259/PIT within 300 ms - legacy IRQ routing differs on this machine\n");
        if (!lapic_present()) klogf("[irq] FATAL: no Local APIC either - no tick source, the system cannot schedule\n");
        else {
            int r=lapic_timer_start(100);
            if (r) klogf("[irq] Local APIC timer failed (%d)\n",r);
            else klogf("[irq] using the Local APIC timer; PS/2 keyboard/mouse are polled from the tick\n");
        }
    }
#endif
#if CONFIG_BOOT_TRACE
    /* Idle watchdog: stays quiet while the timer advances, and dumps the task table
       once per stall if the tick stops moving while the CPU still takes interrupts. */
    { uint32_t last=ticks; int silent=0;
      for (;;){
          asm volatile("hlt");
          if (ticks!=last){ last=ticks; silent=0; continue; }
          if (++silent==4000){
              klogf("[wd] idle loop alive but ticks stuck at %u\n",ticks);
              sched_dump();
              silent=0;
          }
      }
    }
#else
    for (;;) asm volatile("hlt");
#endif
}
