#include "kernel.h"

/* ---------- physical memory (bitmap) ---------- */
#define MAXPAGES (1u<<20)   /* 4 GB (no PAE) */
#define LOWPAGES (0x40000000u/PAGE_SIZE)   /* RAM below 1 GB is identity-mapped: kernel structures, DMA and the heap live there; user data pages may also use RAM above it via kmap() */
static uint8_t bitmap[MAXPAGES/8];
static uint32_t npages, nfree, hint, hint_hi;
static inline int bit(uint32_t i){ return bitmap[i>>3]&(1<<(i&7)); }
static inline void setb(uint32_t i){ bitmap[i>>3]|=1<<(i&7); }
static inline void clrb(uint32_t i){ bitmap[i>>3]&=~(1<<(i&7)); }

void pmm_init(uint32_t mem_top){
    if (mem_top > 0xFFF00000u) mem_top = 0xFFF00000u;
    npages = mem_top/PAGE_SIZE;
    memset(bitmap,0xFF,sizeof bitmap);
    nfree=0;
    for (uint32_t i=0x100000/PAGE_SIZE;i<npages;i++){
        clrb(i); nfree++;
    }
}
void pmm_reserve(uint32_t a, uint32_t b){
    for (uint32_t i=a/PAGE_SIZE;i<(b+PAGE_SIZE-1)/PAGE_SIZE && i<npages;i++) if(!bit(i)){ setb(i); nfree--; }
}
uint32_t pmm_alloc(void){        /* low (identity-mapped) page, zeroed: page tables, DMA buffers, kernel use */
    uint32_t lim=npages<LOWPAGES?npages:LOWPAGES;
    for (uint32_t n=0;n<lim;n++){
        uint32_t i=(hint+n)%lim;
        if (!bit(i)){ setb(i); nfree--; hint=i+1; memset((void*)(i*PAGE_SIZE),0,PAGE_SIZE); return i*PAGE_SIZE; }
    }
    return 0;
}
/* ---------- temporary kernel mapping of RAM above 1 GB ---------- */
#define KMAP_BASE 0xCFC00000u       /* last 4 MB slot of the kernel-only window at USER_TOP, shared by every address space */
static uint32_t *kmap_pt;
static void *kmap(uint32_t pa, int slot){
    if (pa<0x40000000u) return (void*)pa;
    kmap_pt[slot]=(pa&~0xFFFu)|PTE_P|PTE_W;
    uint32_t va=KMAP_BASE+(uint32_t)slot*PAGE_SIZE;
    asm volatile("invlpg (%0)"::"r"(va):"memory");
    return (void*)va;
}
/* read n bytes of ANY physical memory below 4 GB (ACPI tables etc. may sit above the identity-mapped first gigabyte) */
void phys_read(uint32_t pa, void *dst, uint32_t n){
    uint8_t *d=dst;
    while (n){
        uint32_t off=pa&0xFFF, c=PAGE_SIZE-off; if (c>n) c=n;
        uint32_t f=irq_save(); memcpy(d,(uint8_t*)kmap(pa&~0xFFFu,2)+off,c); irq_restore(f);
        d+=c; pa+=c; n-=c;
    }
}
void phys_write(uint32_t pa, const void *src, uint32_t n){
    const uint8_t *s=src;
    while (n){
        uint32_t off=pa&0xFFF, c=PAGE_SIZE-off; if (c>n) c=n;
        uint32_t f=irq_save(); memcpy((uint8_t*)kmap(pa&~0xFFFu,2)+off,s,c); irq_restore(f);
        s+=c; pa+=c; n-=c;
    }
}
/* page for USER DATA: prefers RAM above 1 GB (keeps the low gigabyte free for the kernel), falls back to low RAM. Zeroed. */
uint32_t pmm_alloc_user(void){
    if (npages>LOWPAGES){
        uint32_t span=npages-LOWPAGES;
        for (uint32_t n=0;n<span;n++){
            uint32_t i=LOWPAGES+(hint_hi+n)%span;
            if (!bit(i)){
                setb(i); nfree--; hint_hi=i-LOWPAGES+1;
                uint32_t pa=i*PAGE_SIZE, f=irq_save();
                memset(kmap(pa,0),0,PAGE_SIZE); irq_restore(f);
                return pa;
            }
        }
    }
    return pmm_alloc();
}
void pmm_free(uint32_t pa){ uint32_t i=pa/PAGE_SIZE; if (i<npages && bit(i)){ clrb(i); nfree++; } }
uint32_t pmm_free_count(void){ return nfree; }
uint32_t pmm_total_count(void){ return npages; }
uint32_t pmm_alloc_range(uint32_t n){
    uint32_t run=0;
    for (uint32_t i=0x100000/PAGE_SIZE;i<npages && i<LOWPAGES;i++){
        if (!bit(i)){ if(++run==n){ uint32_t s=i+1-n; for(uint32_t j=s;j<=i;j++){setb(j);nfree--;} return s*PAGE_SIZE; } }
        else run=0;
    }
    return 0;
}

/* ---------- kernel heap ---------- */
struct blk { uint32_t size; uint32_t used; uint32_t pad[2]; };
static uint8_t *hbase; static uint32_t hsize, hused;
void heap_init(uint32_t base, uint32_t size){
    hbase=(uint8_t*)base; hsize=size;
    struct blk *b=(struct blk*)hbase; b->size=size-sizeof(struct blk); b->used=0;
}
uint32_t heap_bad_addr;
int heap_corrupt(void){      /* debug: walk the block chain, 1 if a header looks damaged */
    uint8_t *p=hbase;
    while (p<hbase+hsize){ struct blk *b=(struct blk*)p; if (b->used>1 || b->size==0 || b->size>hsize){ heap_bad_addr=(uint32_t)p; return 1; } p+=sizeof(struct blk)+b->size; }
    if (p!=hbase+hsize){ heap_bad_addr=(uint32_t)p; return 1; }
    return 0;
}
void *kmalloc(size_t n){
    n=(n+15)&~15u; if(!n) n=16;
    uint32_t f=irq_save();
    for (uint8_t *p=hbase; p<hbase+hsize; ){
        struct blk *b=(struct blk*)p;
        if (!b->used && b->size>=n){
            if (b->size >= n+sizeof(struct blk)+16){
                struct blk *nb=(struct blk*)(p+sizeof(struct blk)+n);
                nb->size=b->size-n-sizeof(struct blk); nb->used=0;
                b->size=n;
            }
            b->used=1; hused+=b->size;
            irq_restore(f);
            return p+sizeof(struct blk);
        }
        p+=sizeof(struct blk)+b->size;
    }
    irq_restore(f);
    { uint32_t nb=0, fr=0, mx=0, nf=0; uint8_t *p=hbase;
      while (p<hbase+hsize){ struct blk *b=(struct blk*)p; nb++; if (!b->used){ nf++; fr+=b->size; if (b->size>mx) mx=b->size; } p+=sizeof(struct blk)+b->size; if (b->size==0 || b->size>hsize) break; }
      { uint32_t off[6]={0}, sz[6]={0}, us[6]={0}; int k=0; uint8_t *q=hbase; uint32_t cnt=0;
        while (q<hbase+hsize && cnt<nb){ struct blk *b=(struct blk*)q; off[k%6]=q-hbase; sz[k%6]=b->size; us[k%6]=b->used; k++; cnt++; q+=sizeof(struct blk)+b->size; if (b->size==0||b->size>hsize) break; }
        for (int i=(k>6?k-6:0);i<k;i++) klogf("[heap]   block@%x size %u used %u (pad %08x %08x)\n",off[i%6],sz[i%6],us[i%6],((struct blk*)(hbase+off[i%6]))->pad[0],((struct blk*)(hbase+off[i%6]))->pad[1]); }
      klogf("[heap] out of memory (%u): %u blocks (%u free, %u KB free total, largest free %u KB), scan ended at +%x of %x, used counter %u KB\n",(uint32_t)n,nb,nf,fr>>10,mx>>10,(uint32_t)(p-hbase),hsize,hused>>10); }
    return NULL;
}
void *kzalloc(size_t n){ void *p=kmalloc(n); if(p) memset(p,0,n); return p; }
void kfree(void *ptr){
    if(!ptr) return;
    uint32_t f=irq_save();
    struct blk *b=(struct blk*)((uint8_t*)ptr-sizeof(struct blk));
    hused-=b->size; b->used=0;
    for (uint8_t *p=hbase; p<hbase+hsize; ){
        struct blk *c=(struct blk*)p;
        uint8_t *np=p+sizeof(struct blk)+c->size;
        if (!c->used && np<hbase+hsize){
            struct blk *n2=(struct blk*)np;
            if (!n2->used){ c->size+=sizeof(struct blk)+n2->size; continue; }
        }
        p=np;
    }
    irq_restore(f);
}
void *krealloc(void *p, size_t n){
    if(!p) return kmalloc(n);
    struct blk *b=(struct blk*)((uint8_t*)p-sizeof(struct blk));
    if (b->size>=n) return p;
    void *q=kmalloc(n); if(!q) return NULL;
    memcpy(q,p,b->size); kfree(p); return q;
}
uint32_t heap_used(void){ return hused; }
uint32_t heap_size(void){ return hsize; }

/* ---------- virtual memory ---------- */
uint32_t *kernel_pd;
uint32_t fb_pte_flags=0x18;     /* PTE attribute bits used for EVERY mapping of video memory (kernel PDEs and user mmap): WC via PAT or uncached */
uint32_t vmm_ram_hint[8];       /* physical addresses of RAM above the identity-mapped range that must stay reachable (initrd, multiboot info) */
uint32_t vmm_mmio_hint[16];     /* physical addresses of device MMIO windows to map (uncached 4MB pages) */
/* Device windows (framebuffer, NIC/USB MMIO, Local APIC) live in a kernel-only virtual range starting at USER_TOP (0xC0000000), whatever their
   physical address is. They must NOT be mapped at their physical address: user address spaces own 0x40000000-0xC0000000 and do not inherit kernel
   page-directory entries in that range, so a device at e.g. 0xB0000000 (typical for Intel integrated graphics) vanished as soon as a process ran. */
#define VIO_BASE 0xC0000000u
#define VIO_SLOTS 63   /* slot 63 (0xCFC00000) is the kmap() window */
static struct { uint32_t phys, virt, n; } iomap[24];
static int niomap; static uint32_t vio_next;
static int io_covered(uint32_t phys){ for (int i=0;i<niomap;i++) if (phys>=iomap[i].phys && phys<iomap[i].phys+iomap[i].n*0x400000u) return 1; return 0; }
static void vio_map(uint32_t phys, uint32_t nslots, uint32_t fl){
    uint32_t base=phys&~0x3FFFFFu;
    if (niomap>=24 || vio_next+nslots>VIO_SLOTS) return;
    uint32_t v=VIO_BASE+vio_next*0x400000u;
    for (uint32_t i=0;i<nslots;i++) kernel_pd[(v>>22)+i]=(base+i*0x400000u)|PTE_P|PTE_W|0x80|fl;
    iomap[niomap].phys=base; iomap[niomap].virt=v; iomap[niomap].n=nslots; niomap++; vio_next+=nslots;
}
/* physical device address -> kernel virtual address (valid in every address space); falls back to the physical address when not registered */
/* pages mapped in the user part of an address space (shared device mappings such as the framebuffer are not counted) */
void vmm_user_pages(uint32_t *pd, uint32_t *pages){
    uint32_t n=0;
    if (pd && pd!=kernel_pd)
        for (uint32_t i=(USER_BASE>>22); i<(USER_TOP>>22); i++){
            uint32_t e=pd[i]; if (!(e&1) || (e&0x80)) continue;
            uint32_t *pt=(uint32_t*)(e&~0xFFFu);
            for (int k=0;k<1024;k++) if ((pt[k]&1) && (pt[k]&PTE_U) && !(pt[k]&PTE_NOFREE)) n++;
        }
    *pages=n;
}
uint32_t vmm_id_top;                                    /* end of the identity-mapped RAM */
/* Map an arbitrary physical range (e.g. an AML OperationRegion) uncached into the kernel-only window. The new page-directory
   entries are also copied into every existing address space, because they were cloned from kernel_pd at creation time.      */
void *vmm_ioremap_dyn(uint32_t phys, uint32_t len){
    if (!len) len=1;
    if ((uint64_t)phys+len<=vmm_id_top) return (void*)phys;
    uint32_t last=phys+len-1; if (last<phys) return NULL;
    if (io_covered(phys) && io_covered(last)) return ioremap(phys);
    uint32_t base=phys&~0x3FFFFFu, n=((last>>22)-(base>>22))+1;
    int before=niomap; vio_map(base,n,0x18);                 /* PWT|PCD: uncached */
    if (niomap==before) return NULL;
    uint32_t v=iomap[niomap-1].virt;
    for (int i=0;i<NTASK;i++){ struct task *t=tasks[i]; if (t && t->pd && t->pd!=kernel_pd) for (uint32_t k=0;k<n;k++) t->pd[(v>>22)+k]=kernel_pd[(v>>22)+k]; }
    return ioremap(phys);
}
void *ioremap(uint32_t phys){
    for (int i=0;i<niomap;i++) if (phys>=iomap[i].phys && phys<iomap[i].phys+iomap[i].n*0x400000u) return (void*)(iomap[i].virt+(phys-iomap[i].phys));
    return (void*)phys;
}
void vmm_init(uint32_t ram_top, uint32_t fb_phys){
    kernel_pd=(uint32_t*)pmm_alloc();
    kmap_pt=(uint32_t*)pmm_alloc(); kernel_pd[KMAP_BASE>>22]=(uint32_t)kmap_pt|PTE_P|PTE_W;
    uint32_t n=(ram_top+0x3FFFFF)>>22; if (n>256) n=256;
    vmm_id_top=n<<22;
    for (uint32_t i=0;i<n;i++) kernel_pd[i]=(i<<22)|PTE_P|PTE_W|0x80;
    for (int k=0;k<8;k+=2) if (vmm_ram_hint[k]) for (uint32_t i=vmm_ram_hint[k]>>22;i<=(vmm_ram_hint[k+1]>>22) && i<1024;i++) if (i>=n && i>=(USER_TOP>>22)) kernel_pd[i]=(i<<22)|PTE_P|PTE_W|0x80;   /* RAM ranges above the identity map */
    if (fb_phys){
        /* Framebuffer: write-combining via PAT entry 4 (PAT=1,PCD=0,PWT=0 -> index 4) when the CPU has PAT, else uncached. */
        uint32_t a,b,c,d; asm volatile("cpuid":"=a"(a),"=b"(b),"=c"(c),"=d"(d):"a"(1));
        uint32_t fl=0x18;
#if CONFIG_FB_WRITE_COMBINING
        if (d&(1u<<16)){
            uint32_t lo,hi; asm volatile("rdmsr":"=a"(lo),"=d"(hi):"c"(0x277));
            hi=(hi&~0xFFu)|0x01;                                /* PA4 = WC */
            asm volatile("wbinvd; wrmsr"::"a"(lo),"d"(hi),"c"(0x277):"memory");
            fl=0x1000; fb_pte_flags=0x80;                        /* 4KB PTE: PAT bit 7 (PDE: bit 12) with PCD=PWT=0 -> PAT index 4 = WC */
        }
#endif
        vio_map(fb_phys,4,fl);                                  /* 16 MB window for the framebuffer */
    }
    for (int k=0;k<16;k++) if (vmm_mmio_hint[k] && !io_covered(vmm_mmio_hint[k])) vio_map(vmm_mmio_hint[k],2,0x18);   /* 8 MB uncached per device window */
    /* Do not trust the state the firmware left behind: PSE on; SMEP/SMAP/UMIP/PCIDE/PKE/CET/PKS off (the kernel touches user memory freely);
       CR0: no EM/TS/AM/CD/NW, MP+NE on, then a clean FPU. */
    uint32_t cr4; asm volatile("mov %%cr4,%0":"=r"(cr4));
    cr4=(cr4|0x10)&~((1u<<20)|(1u<<21)|(1u<<11)|(1u<<17)|(1u<<22)|(1u<<23)|(1u<<24));
    asm volatile("mov %0,%%cr4"::"r"(cr4));
    { uint32_t c0; asm volatile("mov %%cr0,%0":"=r"(c0)); c0&=~((1u<<2)|(1u<<3)|(1u<<18)|(1u<<29)|(1u<<30)); c0|=(1u<<1)|(1u<<5); asm volatile("mov %0,%%cr0\n\tfninit"::"r"(c0)); }
    load_cr3((uint32_t)kernel_pd);
    uint32_t cr0; asm volatile("mov %%cr0,%0":"=r"(cr0)); cr0|=0x80000000u; asm volatile("mov %0,%%cr0"::"r"(cr0));
}
static inline int user_pde(uint32_t i){ return i>=(USER_BASE>>22) && i<(USER_TOP>>22); }
uint32_t *vmm_new_pd(void){
    uint32_t *pd=(uint32_t*)pmm_alloc(); if(!pd) return NULL;
    for (int i=0;i<1024;i++) if(!user_pde(i)) pd[i]=kernel_pd[i];
    return pd;
}
int vmm_map(uint32_t *pd, uint32_t va, uint32_t pa, uint32_t flags){
    uint32_t di=va>>22, ti=(va>>12)&0x3FF;
    if (!user_pde(di)) return -1;
    if (!(pd[di]&PTE_P)){
        uint32_t t=pmm_alloc(); if(!t) return -1;
        pd[di]=t|PTE_P|PTE_W|PTE_U;
    }
    uint32_t *pt=(uint32_t*)(pd[di]&~0xFFF);
    pt[ti]=(pa&~0xFFF)|flags|PTE_P;
    asm volatile("invlpg (%0)"::"r"(va):"memory");
    return 0;
}
uint32_t vmm_phys(uint32_t *pd, uint32_t va){
    uint32_t di=va>>22;
    if (!user_pde(di) || !(pd[di]&PTE_P)) return 0;
    uint32_t *pt=(uint32_t*)(pd[di]&~0xFFF);
    uint32_t e=pt[(va>>12)&0x3FF];
    return (e&PTE_P) ? ((e&~0xFFF)|(va&0xFFF)) : 0;
}
void vmm_free(uint32_t *pd){
    for (uint32_t di=USER_BASE>>22; di<(USER_TOP>>22); di++){
        if (!(pd[di]&PTE_P)) continue;
        uint32_t *pt=(uint32_t*)(pd[di]&~0xFFF);
        for (int i=0;i<1024;i++) if ((pt[i]&PTE_P) && !(pt[i]&PTE_NOFREE)) pmm_free(pt[i]&~0xFFF);
        pmm_free((uint32_t)pt);
    }
    pmm_free((uint32_t)pd);
}
uint32_t *vmm_clone(uint32_t *src){
    uint32_t *pd=vmm_new_pd(); if(!pd) return NULL;
    for (uint32_t di=USER_BASE>>22; di<(USER_TOP>>22); di++){
        if (!(src[di]&PTE_P)) continue;
        uint32_t *pt=(uint32_t*)(src[di]&~0xFFF);
        for (int i=0;i<1024;i++){
            if (!(pt[i]&PTE_P)) continue;
            uint32_t va=(di<<22)|(i<<12);
            if (pt[i]&PTE_NOFREE){ vmm_map(pd,va,pt[i]&~0xFFF,pt[i]&0xFFF); continue; }
            uint32_t pg=pmm_alloc_user();
            if (!pg){ vmm_free(pd); return NULL; }
            { uint32_t f=irq_save(); memcpy(kmap(pg,0),kmap(pt[i]&~0xFFF,1),PAGE_SIZE); irq_restore(f); }
            vmm_map(pd,va,pg,pt[i]&0xFFF);
        }
    }
    return pd;
}
int vmm_alloc_range(uint32_t *pd, uint32_t va, uint32_t len){
    uint32_t s=va&~0xFFF, e=(va+len+0xFFF)&~0xFFF;
    for (uint32_t a=s;a<e;a+=PAGE_SIZE){
        if (vmm_phys(pd,a)) continue;
        uint32_t pg=pmm_alloc_user(); if(!pg) return -1;
        if (vmm_map(pd,a,pg,PTE_W|PTE_U)) return -1;
    }
    return 0;
}
int copy_to_pd(uint32_t *pd, uint32_t va, const void *src, uint32_t len){
    const uint8_t *s=src;
    while (len){
        uint32_t pa=vmm_phys(pd,va); if(!pa) return -1;
        uint32_t n=PAGE_SIZE-(va&0xFFF); if(n>len) n=len;
        { uint32_t f=irq_save(); memcpy((uint8_t*)kmap(pa&~0xFFFu,0)+(pa&0xFFF),s,n); irq_restore(f); }
        va+=n; s+=n; len-=n;
    }
    return 0;
}
