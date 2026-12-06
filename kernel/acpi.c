/* Minimal ACPI: locate the tables, parse the FADT, and provide
 *   - S5 power off (SLP_TYP is taken from the DSDT's _S5_ object, no AML interpreter needed),
 *   - reboot through the ACPI reset register (falling back to the keyboard controller / triple fault),
 *   - the fixed-hardware power button (polled from the timer tick).
 * Not implemented: AML interpreter, battery/thermal/AC adapter, S3 sleep, SCI interrupts. */
#include "kernel.h"

static uint16_t pm1a_cnt, pm1b_cnt, pm1a_sts, pm1a_en, smi_cmd;
static uint8_t  acpi_enable_val, reset_val, reset_space, have_reset, slp_a, slp_b, have_s5, have_fadt, btn_on;
static uint32_t reset_addr, fadt_flags;
static int ncpu_madt;

static uint8_t sum8(const uint8_t *p,uint32_t n){ uint8_t s=0; while(n--) s+=*p++; return s; }

/* UEFI firmware does not put the RSDP in the BIOS areas; with a UEFI-booted GRUB it lives in ACPI reclaimable/NVS memory. main.c hands us those ranges. */
static uint32_t acpi_rng[16][2]; static int acpi_nrng;
void acpi_add_range(uint32_t base, uint32_t len){ if (acpi_nrng<16 && len) { acpi_rng[acpi_nrng][0]=base; acpi_rng[acpi_nrng][1]=base+len; acpi_nrng++; } }
uint32_t acpi_rsdp_phys;
static uint32_t find_rsdp(void){
    uint8_t b[20]; uint16_t ebda=0; phys_read(0x40E,&ebda,2);
    uint32_t ranges[2][2]={{(uint32_t)ebda<<4,((uint32_t)ebda<<4)+1024},{0xE0000,0x100000}};
    for (int r=0;r<2;r++){
        if (r==0 && ebda<0x80) continue;
        for (uint32_t a=ranges[r][0];a<ranges[r][1];a+=16){
            phys_read(a,b,20);
            if (!memcmp(b,"RSD PTR ",8) && !sum8(b,20)) return a;
        }
    }
    for (int r=0;r<acpi_nrng;r++)
        for (uint32_t a=(acpi_rng[r][0]+15)&~15u;a+20<=acpi_rng[r][1];a+=16){
            phys_read(a,b,20);
            if (!memcmp(b,"RSD PTR ",8) && !sum8(b,20)) return a;
        }
    return 0;
}

static void parse_dsdt(uint32_t pa){
    uint32_t h[3]; phys_read(pa,h,12); uint32_t len=h[1];
    if (len<44 || len>0x400000) return;
    uint8_t *t=kmalloc(len); if (!t) return;
    phys_read(pa,t,len);
    for (uint32_t i=36;i+16<len;i++){
        if (memcmp(t+i,"_S5_",4)) continue;
        if (t[i+4]!=0x12 && !(i>0 && t[i-1]==0x08 && t[i+4]==0x12)) continue;
        uint32_t q=i+5;                                              /* PkgLength */
        q += 1 + ((t[q]>>6)&3); q++;                                 /* skip it and NumElements */
        uint8_t v[2];
        for (int k=0;k<2;k++){
            if (q>=len) goto out;
            if (t[q]==0x0A){ v[k]=t[q+1]; q+=2; } else if (t[q]==0x00||t[q]==0x01){ v[k]=t[q]; q++; } else goto out;
        }
        slp_a=v[0]&7; slp_b=v[1]&7; have_s5=1; break;
    }
out: kfree(t);
}

static void gas_reset_setup(const uint8_t *f,uint32_t len){
    if (len>=129 && (fadt_flags&(1u<<10)) && f[116]<=1){ reset_space=f[116]; reset_addr=*(uint32_t*)(f+120); reset_val=f[128]; have_reset=1; }
}

void acpi_init(void){
    uint32_t rp=find_rsdp(); acpi_rsdp_phys=rp;
    if (!rp){ klogf("[acpi] no RSDP found (legacy PC-AT power control only)\n"); return; }
    uint8_t r[36]; phys_read(rp,r,36);
    uint32_t sdt=*(uint32_t*)(r+16); int is64=0;
    if (r[15]>=2 && *(uint32_t*)(r+28) && !*(uint32_t*)(r+32)){ sdt=*(uint32_t*)(r+24); is64=1; }       /* XSDT below 4 GB */
    uint32_t hd[9]; phys_read(sdt,hd,36); uint32_t len=hd[1];
    if (len<36 || len>0x100000){ klogf("[acpi] bad %s\n",is64?"XSDT":"RSDT"); return; }
    uint8_t *tab=kmalloc(len); if (!tab) return; phys_read(sdt,tab,len);
    int esz=is64?8:4, n=(int)((len-36)/esz);
    klogf("[acpi] RSDP at %05x rev %d, %s at %08x with %d tables:",rp,r[15],is64?"XSDT":"RSDT",sdt,n);
    for (int i=0;i<n;i++){
        uint32_t pa=*(uint32_t*)(tab+36+i*esz); uint8_t sig[4]; phys_read(pa,sig,4);
        klogf(" %c%c%c%c",sig[0],sig[1],sig[2],sig[3]);
        if (!memcmp(sig,"FACP",4)){
            uint32_t flen=0; phys_read(pa+4,&flen,4); if (flen<116 || flen>0x400) continue;
            uint8_t f[0x400]; phys_read(pa,f,flen);
            smi_cmd=(uint16_t)*(uint32_t*)(f+48); acpi_enable_val=f[52];
            pm1a_sts=(uint16_t)*(uint32_t*)(f+56); pm1a_cnt=(uint16_t)*(uint32_t*)(f+64); pm1b_cnt=(uint16_t)*(uint32_t*)(f+68);
            uint8_t evtlen=f[88]; pm1a_en=pm1a_sts+evtlen/2; fadt_flags=*(uint32_t*)(f+112);
            gas_reset_setup(f,flen);
            uint32_t dsdt=*(uint32_t*)(f+40);
            if (flen>=148 && *(uint32_t*)(f+140) && !*(uint32_t*)(f+144)) dsdt=*(uint32_t*)(f+140);
            have_fadt=1; if (dsdt) parse_dsdt(dsdt);
        } else if (!memcmp(sig,"APIC",4)){
            uint32_t mlen=0; phys_read(pa+4,&mlen,4);
            if (mlen>44 && mlen<0x2000){ uint8_t *m=kmalloc(mlen); if (m){ phys_read(pa,m,mlen);
                for (uint32_t o=44;o+2<=mlen && m[o+1];o+=m[o+1]) if (m[o]==0 && o+8<=mlen && (m[o+4]&1)) ncpu_madt++;
                kfree(m); } }
        }
    }
    klogf("\n"); kfree(tab);
    if (!have_fadt){ klogf("[acpi] no FADT\n"); return; }
    if (pm1a_cnt && !(inw(pm1a_cnt)&1) && smi_cmd && acpi_enable_val){            /* hand control from the firmware (SMM) to the OS */
        outb(smi_cmd,acpi_enable_val); for (int i=0;i<300 && !(inw(pm1a_cnt)&1);i++) for (volatile int d=0;d<20000;d++);
    }
    klogf("[acpi] PM1a_CNT %04x SMI_CMD %04x SCI_EN=%d, S5 %s (SLP_TYP %d/%d), reset reg %s, %d CPU(s) in MADT\n",pm1a_cnt,smi_cmd,pm1a_cnt?(inw(pm1a_cnt)&1):0,
          have_s5?"found":"NOT found",slp_a,slp_b,have_reset?"yes":"no",ncpu_madt);
    if (pm1a_sts && pm1a_en && !(fadt_flags&(1u<<4))){ outw(pm1a_sts,0x100); outw(pm1a_en,inw(pm1a_en)|0x100); btn_on=1; klogf("[acpi] fixed power button enabled\n"); }
}

int acpica_poweroff(void);
void acpi_poweroff(void){
    klogf("[acpi] powering off\n");
    acpica_poweroff();                                       /* AML way (_PTS, \_S5) when the interpreter runs; falls through otherwise */
    if (have_fadt && have_s5 && pm1a_cnt){
        if (!(inw(pm1a_cnt)&1) && smi_cmd && acpi_enable_val){ outb(smi_cmd,acpi_enable_val); for (volatile int d=0;d<2000000;d++); }
        outw(pm1a_cnt,(uint16_t)((slp_a<<10)|(1<<13)));
        if (pm1b_cnt) outw(pm1b_cnt,(uint16_t)((slp_b<<10)|(1<<13)));
        for (volatile int d=0;d<5000000;d++);
    }
    outw(0x604,0x2000); outw(0xB004,0x2000); outw(0x4004,0x3400);             /* QEMU / Bochs / VirtualBox */
    klogf("[acpi] power off did not work; halting\n");
    asm volatile("cli"); for(;;) asm volatile("hlt");
}

void acpi_reboot(void){
    klogf("[acpi] rebooting\n");
    if (have_reset){
        if (reset_space==1) outb((uint16_t)reset_addr,reset_val);
        else if (reset_addr<0x40000000u) *(volatile uint8_t*)reset_addr=reset_val;
        for (volatile int d=0;d<3000000;d++);
    }
    outb(0x64,0xFE); for (volatile int d=0;d<3000000;d++);                    /* keyboard controller reset line */
    outb(0xCF9,0x06); for (volatile int d=0;d<3000000;d++);                   /* chipset reset control register */
    static struct { uint16_t l; uint32_t b; } __attribute__((packed)) nidt={0,0};
    asm volatile("lidt %0; int3"::"m"(nidt));                                  /* triple fault */
    for(;;) asm volatile("hlt");
}

void acpi_tick(void){
    static int div;
    if (!btn_on) return;
    if (++div<10) return;
    div=0;                                                                     /* ~10 Hz */
    if (inw(pm1a_sts)&0x100){ outw(pm1a_sts,0x100); klogf("[acpi] power button pressed\n"); acpi_poweroff(); }
}
