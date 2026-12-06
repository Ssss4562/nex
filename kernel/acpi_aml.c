/* AML support: starts the ACPICA interpreter and uses it for batteries (_BIF/_BIX/_BST), AC adapters (_PSR), thermal zones (_TMP,
   _CRT, _PSV, _HOT), the embedded controller (EC operation regions, polled) and the power-off sequence (_PTS, \_S5).
   Results are exported as text in /proc/acpi/{battery,ac,thermal,devices}. */
#include "kernel.h"
#undef ETIMEDOUT
#include "acpi.h"
#include "accommon.h"
#include "acresrc.h"

extern uint32_t acpi_rsdp_phys;
int acpica_ready;
static int acpica_failed;
#define ACP_OK(s) ACPI_SUCCESS(s)

/* ---------------- embedded controller (PNP0C09): register space accessed with command/data ports 0x66/0x62 ---------------- */
static uint16_t ec_data, ec_cmd; static int ec_found;
static int ec_wait(uint8_t mask, uint8_t want){
    for (int i=0;i<200000;i++){ if (((inb(ec_cmd)&mask)?1:0)==want) return 0; AcpiOsStall(1); }
    return -1;
}
static ACPI_STATUS ec_handler(UINT32 func, ACPI_PHYSICAL_ADDRESS addr, UINT32 bits, UINT64 *value, void *hctx, void *rctx){
    (void)hctx; (void)rctx;
    if (!ec_found || bits%8 || bits>64) return AE_BAD_PARAMETER;
    uint32_t nbytes=bits/8; uint64_t v=0; uint32_t f=irq_save();
    for (uint32_t i=0;i<nbytes;i++){
        uint8_t a=(uint8_t)(addr+i);
        if (func==ACPI_READ){
            if (ec_wait(2,0)) goto fail; outb(ec_cmd,0x80);          /* RD_EC */
            if (ec_wait(2,0)) goto fail; outb(ec_data,a);
            if (ec_wait(1,1)) goto fail; v|=(uint64_t)inb(ec_data)<<(8*i);
        } else {
            if (ec_wait(2,0)) goto fail; outb(ec_cmd,0x81);          /* WR_EC */
            if (ec_wait(2,0)) goto fail; outb(ec_data,a);
            if (ec_wait(2,0)) goto fail; outb(ec_data,(uint8_t)(*value>>(8*i)));
        }
    }
    if (func==ACPI_READ) *value=v;
    irq_restore(f); return AE_OK;
fail: irq_restore(f); return AE_TIME;
}
static ACPI_STATUS ec_res_cb(ACPI_RESOURCE *r, void *ctx){
    int *n=ctx;
    if (r->Type==ACPI_RESOURCE_TYPE_IO){ uint16_t p=r->Data.Io.Minimum; if (*n==0) ec_data=p; else if (*n==1) ec_cmd=p; (*n)++; }
    return AE_OK;
}
static ACPI_STATUS ec_dev_cb(ACPI_HANDLE h, UINT32 lvl, void *ctx, void **ret){
    if (ec_found) return AE_OK;
    int n=0; AcpiWalkResources(h,"_CRS",ec_res_cb,&n);
    if (n<2){ ec_data=0; ec_cmd=0; return AE_OK; }
    if (ACP_OK(AcpiInstallAddressSpaceHandler(h,ACPI_ADR_SPACE_EC,ec_handler,NULL,NULL))){ ec_found=1; klogf("[acpi] embedded controller: data port %04x, command port %04x (polled)\n",ec_data,ec_cmd); }
    return AE_OK;
}

/* ---------------- helpers ---------------- */
static int eval_int(ACPI_HANDLE h, const char *name, UINT64 *out){
    ACPI_BUFFER b={ACPI_ALLOCATE_BUFFER,NULL}; ACPI_STATUS s=AcpiEvaluateObject(h,(char*)name,NULL,&b);
    if (ACPI_FAILURE(s)) return -1;
    ACPI_OBJECT *o=b.Pointer; int r=-1;
    if (o && o->Type==ACPI_TYPE_INTEGER){ *out=o->Integer.Value; r=0; }
    if (b.Pointer) AcpiOsFree(b.Pointer);
    return r;
}
static int dev_present(ACPI_HANDLE h){ UINT64 v; if (eval_int(h,"_STA",&v)) return 1; return (v&1)!=0; }   /* no _STA = present */

#define MAXDEV 8
struct bat { ACPI_HANDLE h; char path[24]; };
static struct bat bats[MAXDEV]; static int nbat;
static ACPI_HANDLE acs[MAXDEV]; static int nac;
struct tz { ACPI_HANDLE h; char name[8]; };
static struct tz tzs[MAXDEV]; static int ntz;
static char devlist[1024]; static int devlen;

static ACPI_STATUS find_cb(ACPI_HANDLE h, UINT32 lvl, void *ctx, void **ret){
    ACPI_DEVICE_INFO *info=NULL; if (ACPI_FAILURE(AcpiGetObjectInfo(h,&info)) || !info) return AE_OK;
    char hid[16]=""; if ((info->Valid&ACPI_VALID_HID) && info->HardwareId.String) strncpy(hid,info->HardwareId.String,15);
    char nm[8]; memcpy(nm,&info->Name,4); nm[4]=0;
    if (hid[0] && devlen<(int)sizeof devlist-40) devlen+=ksnprintf(devlist+devlen,sizeof devlist-devlen,"%s\t%s\n",nm,hid);
    if (!strcmp(hid,"PNP0C0A") && nbat<MAXDEV){ bats[nbat].h=h; strcpy(bats[nbat].path,nm); nbat++; }
    else if (!strcmp(hid,"ACPI0003") && nac<MAXDEV) acs[nac++]=h;
    AcpiOsFree(info); return AE_OK;
}
static ACPI_STATUS tz_cb(ACPI_HANDLE h, UINT32 lvl, void *ctx, void **ret){
    if (ntz<MAXDEV){ ACPI_BUFFER nb={ACPI_ALLOCATE_BUFFER,NULL}; tzs[ntz].name[0]=0;
        if (ACP_OK(AcpiGetName(h,ACPI_SINGLE_NAME,&nb)) && nb.Pointer){ strncpy(tzs[ntz].name,nb.Pointer,7); tzs[ntz].name[7]=0; AcpiOsFree(nb.Pointer); }
        tzs[ntz++].h=h; }
    return AE_OK;
}

/* ---------------- /proc/acpi/* text generators ---------------- */
static int pkg_int(ACPI_OBJECT *p, int i, UINT32 *out){
    if (!p || p->Type!=ACPI_TYPE_PACKAGE || i>=(int)p->Package.Count) return -1;
    ACPI_OBJECT *e=&p->Package.Elements[i]; if (e->Type!=ACPI_TYPE_INTEGER) return -1;
    *out=(UINT32)e->Integer.Value; return 0;
}
static const char *pkg_str(ACPI_OBJECT *p, int i){
    if (!p || p->Type!=ACPI_TYPE_PACKAGE || i>=(int)p->Package.Count) return "";
    ACPI_OBJECT *e=&p->Package.Elements[i]; return e->Type==ACPI_TYPE_STRING?e->String.Pointer:"";
}
void acpi_proc_battery(char *o, int n){
    int w=0;
    if (!acpica_ready){ ksnprintf(o,n,"ACPI AML interpreter not running\n"); return; }
    if (!nbat){ ksnprintf(o,n,"no battery\n"); return; }
    for (int i=0;i<nbat;i++){
        ACPI_HANDLE h=bats[i].h; w+=ksnprintf(o+w,n-w,"battery %s:\n",bats[i].path);
        if (!dev_present(h)){ w+=ksnprintf(o+w,n-w,"  present: no\n"); continue; }
        ACPI_BUFFER ib={ACPI_ALLOCATE_BUFFER,NULL}, sb={ACPI_ALLOCATE_BUFFER,NULL};
        UINT32 unit=0,design=0,full=0,volt=0,state=0,rate=0,rem=0,pvolt=0; const char *model="",*serial="";
        int bix=0; ACPI_STATUS st=AcpiEvaluateObject(h,"_BIX",NULL,&ib);
        if (ACPI_FAILURE(st)){ if (ib.Pointer){ AcpiOsFree(ib.Pointer); ib.Pointer=NULL; } ib.Length=ACPI_ALLOCATE_BUFFER; st=AcpiEvaluateObject(h,"_BIF",NULL,&ib); } else bix=1;
        if (ACP_OK(st) && ib.Pointer){ ACPI_OBJECT *p=ib.Pointer; int d=bix;
            pkg_int(p,d+0,&unit); pkg_int(p,d+1,&design); pkg_int(p,d+2,&full); pkg_int(p,d+4,&volt);
            model=pkg_str(p,bix?16:9); serial=pkg_str(p,bix?17:10);
            w+=ksnprintf(o+w,n-w,"  present: yes\n  model: %s\n  serial: %s\n  unit: %s\n  design capacity: %u\n  last full capacity: %u\n  design voltage: %u mV\n",
                         model,serial,unit?"mAh":"mWh",design,full,volt);
        } else w+=ksnprintf(o+w,n-w,"  present: yes (no _BIF/_BIX)\n");
        if (ACP_OK(AcpiEvaluateObject(h,"_BST",NULL,&sb)) && sb.Pointer){ ACPI_OBJECT *p=sb.Pointer;
            pkg_int(p,0,&state); pkg_int(p,1,&rate); pkg_int(p,2,&rem); pkg_int(p,3,&pvolt);
            const char *sn=(state&2)?"charging":(state&1)?"discharging":"charged"; if (state&4) sn="critical";
            w+=ksnprintf(o+w,n-w,"  state: %s\n  present rate: %u\n  remaining capacity: %u\n  present voltage: %u mV\n",sn,rate==0xFFFFFFFFu?0:rate,rem,pvolt);
            if (full && rem!=0xFFFFFFFFu){ uint32_t pct=(rem<40000000u)?rem*100/full:rem/(full/100?full/100:1); if (pct>100) pct=100; w+=ksnprintf(o+w,n-w,"  percentage: %u\n",pct); }
        }
        if (ib.Pointer) AcpiOsFree(ib.Pointer); if (sb.Pointer) AcpiOsFree(sb.Pointer);
    }
}
void acpi_proc_ac(char *o, int n){
    int w=0; if (!acpica_ready){ ksnprintf(o,n,"ACPI AML interpreter not running\n"); return; }
    if (!nac){ ksnprintf(o,n,"no AC adapter\n"); return; }
    for (int i=0;i<nac;i++){ UINT64 v; int r=eval_int(acs[i],"_PSR",&v); w+=ksnprintf(o+w,n-w,"ac adapter %d: %s\n",i,r?"unknown":(v?"on-line":"off-line")); }
}
void acpi_proc_thermal(char *o, int n){
    int w=0; if (!acpica_ready){ ksnprintf(o,n,"ACPI AML interpreter not running\n"); return; }
    if (!ntz){ ksnprintf(o,n,"no thermal zone\n"); return; }
    static const char *th[]={"_CRT","_HOT","_PSV","_AC0"};
    for (int i=0;i<ntz;i++){
        UINT64 v; if (eval_int(tzs[i].h,"_TMP",&v)) { w+=ksnprintf(o+w,n-w,"thermal zone %s: temperature unavailable\n",tzs[i].name); continue; }
        int dk=(int)v-2732; int c10=dk;                                   /* deci-Kelvin -> deci-Celsius */
        w+=ksnprintf(o+w,n-w,"thermal zone %s: temperature %d.%d C\n",tzs[i].name,c10/10,(c10<0?-c10:c10)%10);
        for (int k=0;k<4;k++) if (!eval_int(tzs[i].h,(char*)th[k],&v)){ int t=(int)v-2732; w+=ksnprintf(o+w,n-w,"  %s: %d.%d C\n",th[k]+1,t/10,(t<0?-t:t)%10); }
    }
}
void acpi_proc_devices(char *o, int n){ if (!acpica_ready) ksnprintf(o,n,"ACPI AML interpreter not running\n"); else ksnprintf(o,n,"%s",devlist); }

/* ---------------- start-up ---------------- */
void acpica_init(void){
    if (!acpi_rsdp_phys) return;
    ACPI_STATUS s;
    if (ACPI_FAILURE(s=AcpiInitializeSubsystem())){ klogf("[acpi] ACPICA init failed: %s\n",AcpiFormatException(s)); acpica_failed=1; return; }
    if (ACPI_FAILURE(s=AcpiInitializeTables(NULL,16,TRUE))){ klogf("[acpi] ACPICA tables: %s\n",AcpiFormatException(s)); acpica_failed=1; return; }
    if (ACPI_FAILURE(s=AcpiLoadTables())){ klogf("[acpi] ACPICA cannot load tables: %s\n",AcpiFormatException(s)); acpica_failed=1; return; }
    if (ACPI_FAILURE(s=AcpiEnableSubsystem(ACPI_NO_ACPI_ENABLE|ACPI_NO_EVENT_INIT))){ klogf("[acpi] ACPICA enable: %s\n",AcpiFormatException(s)); acpica_failed=1; return; }
    AcpiGetDevices("PNP0C09",ec_dev_cb,NULL,NULL);                          /* EC handler before any _INI/_STA runs */
    if (ACPI_FAILURE(s=AcpiInitializeObjects(ACPI_FULL_INITIALIZATION))){ klogf("[acpi] ACPICA object init: %s\n",AcpiFormatException(s)); }
    AcpiGetDevices(NULL,find_cb,NULL,NULL);
    void *r; AcpiWalkNamespace(ACPI_TYPE_THERMAL,ACPI_ROOT_OBJECT,ACPI_UINT32_MAX,tz_cb,NULL,NULL,&r);
    acpica_ready=1;
    klogf("[acpi] AML interpreter (ACPICA %08x) ready: %d battery, %d AC adapter, %d thermal zone(s)%s\n",ACPI_CA_VERSION,nbat,nac,ntz,ec_found?", EC":"");
}
int acpica_poweroff(void){          /* _PTS(5), \_S5, write SLP_TYP|SLP_EN; returns only if it did not work */
    if (!acpica_ready) return -1;
    if (ACPI_FAILURE(AcpiEnterSleepStatePrep(5))) return -1;
    asm volatile("cli");
    AcpiEnterSleepState(5);
    return -1;
}
