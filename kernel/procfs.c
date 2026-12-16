#include "kernel.h"

static struct inode *proc_root;
static int proc_pids[NTASK];

static int pf_text(struct file *f, void *b, size_t n, void (*gen)(char *, int))
{
    static char buf[4096]; gen(buf,sizeof buf);
    uint32_t len=strlen(buf);
    if (f->pos>=len) return 0;
    if (n>len-f->pos) n=len-f->pos;
    memcpy(b,buf+f->pos,n); f->pos+=n; return (int)n;
}
static void g_meminfo(char *o,int n){
    uint32_t tot=pmm_total_count()*4, fr=pmm_free_count()*4;
    ksnprintf(o,n,"MemTotal:       %8u kB\nMemFree:        %8u kB\nMemAvailable:   %8u kB\nBuffers:               0 kB\nCached:                0 kB\nSwapTotal:             0 kB\nSwapFree:              0 kB\nKernelHeapUsed: %8u kB\nKernelHeapSize: %8u kB\n",tot,fr,fr,(unsigned)(heap_used()>>10),(unsigned)(heap_size()>>10));
}
static void g_uptime(char *o,int n){ ksnprintf(o,n,"%u.%02u %u.%02u\n",ticks/100,ticks%100,ticks/100,ticks%100); }
static void g_version(char *o,int n){ ksnprintf(o,n,"Nex version " CONFIG_VERSION " (nex@build) (gcc) #1 SMP\n"); }
static void g_cpuinfo(char *o,int n){
    uint32_t a,b,c,d; char v[13];
    asm volatile("cpuid":"=a"(a),"=b"(b),"=c"(c),"=d"(d):"a"(0));
    memcpy(v,&b,4); memcpy(v+4,&d,4); memcpy(v+8,&c,4); v[12]=0;
    char model[49]; memset(model,0,sizeof model);
    asm volatile("cpuid":"=a"(a):"a"(0x80000000):"ebx","ecx","edx");
    if (a>=0x80000004){ for (int i=0;i<3;i++){ uint32_t r[4]; asm volatile("cpuid":"=a"(r[0]),"=b"(r[1]),"=c"(r[2]),"=d"(r[3]):"a"(0x80000002+i)); memcpy(model+16*i,r,16); } }
    char *m=model; while(*m==' ') m++;
    ksnprintf(o,n,"processor\t: 0\nvendor_id\t: %s\ncpu family\t: 6\nmodel name\t: %s\ncpu MHz\t\t: 0.000\nflags\t\t: fpu pse tsc\n",v,*m?m:"i686");
}
static void g_mounts(char *o,int n){ ksnprintf(o,n,"rootfs / rootfs rw 0 0\nproc /proc proc rw 0 0\ntmpfs /tmp tmpfs rw 0 0\ndevtmpfs /dev devtmpfs rw 0 0\n"); }
static void g_stat(char *o,int n){ ksnprintf(o,n,"cpu  %u 0 0 %u 0 0 0 0 0 0\ncpu0 %u 0 0 %u 0 0 0 0 0 0\nbtime %u\nprocesses 1\n",ticks/2,ticks/2,ticks/2,ticks/2,boot_time); }
void acpi_proc_battery(char*,int); void acpi_proc_ac(char*,int); void acpi_proc_thermal(char*,int); void acpi_proc_devices(char*,int);
static void g_acpi_battery(char *o,int n){ acpi_proc_battery(o,n); } static void g_acpi_ac(char *o,int n){ acpi_proc_ac(o,n); }
static void g_acpi_thermal(char *o,int n){ acpi_proc_thermal(o,n); } static void g_acpi_devices(char *o,int n){ acpi_proc_devices(o,n); }
static void g_cmdline(char *o,int n){ ksnprintf(o,n,"%s\n",cmdline_all()); }
static int sysrq_write(struct file *f, const void *buf, size_t n){ (void)f; if (!n) return 0; if (!uptr_ok(buf,1)) return -EFAULT; sysrq_trigger(((const char*)buf)[0]); return (int)n; }
static const struct fops ops_sysrq={NULL,sysrq_write,NULL,NULL,NULL};
static void g_loadavg(char *o,int n){ ksnprintf(o,n,"0.00 0.00 0.00 1/1 1\n"); }
static void g_filesystems(char *o,int n){ ksnprintf(o,n,"nodev\tproc\nnodev\ttmpfs\nnodev\tdevtmpfs\n"); }

#define DEF(name) static int rd_##name(struct file *f, void *b, size_t n){ return pf_text(f,b,n,g_##name); }
void net_proc_dev(char *o, int n); void net_proc_route(char *o, int n);
static void g_netdev(char *o,int n){ net_proc_dev(o,n); }
static void g_netroute(char *o,int n){ net_proc_route(o,n); }
void net_proc_nex(char *o, int n); static void g_nexnet(char *o,int n){ net_proc_nex(o,n); }
void pci_proc(char *o, int n); static void g_pci(char *o,int n){ pci_proc(o,n); }
DEF(cmdline) DEF(acpi_battery) DEF(acpi_ac) DEF(acpi_thermal) DEF(acpi_devices)
DEF(meminfo) DEF(uptime) DEF(version) DEF(cpuinfo) DEF(mounts) DEF(stat) DEF(loadavg) DEF(filesystems)
#define OPS(name) static const struct fops ops_##name={rd_##name,NULL,NULL,NULL,NULL};
DEF(netdev) DEF(netroute) DEF(nexnet) DEF(pci) OPS(netdev) OPS(netroute) OPS(nexnet) OPS(pci)
OPS(cmdline) OPS(acpi_battery) OPS(acpi_ac) OPS(acpi_thermal) OPS(acpi_devices) OPS(meminfo) OPS(uptime) OPS(version) OPS(cpuinfo) OPS(mounts) OPS(stat) OPS(loadavg) OPS(filesystems)

static struct task *pid_task(struct inode *n){ return task_find((int)n->priv); }
static int rd_pstat(struct file *f, void *b, size_t n){
    static char buf[512]; struct task *t=pid_task(f->ino); if(!t) return 0;
    char st = t->state==T_RUN?'R' : t->state==T_SLEEP?'S' : 'Z';
    ksnprintf(buf,sizeof buf,"%d (%s) %c %d %d %d 0 -1 0 0 0 0 0 %u 0 0 0 20 0 1 0 %u %u 0\n",t->pid,t->name,st,t->ppid,t->pgid,t->sid,t->cpu_ticks,t->start_tick,(uint32_t)0x1000000);
    uint32_t len=strlen(buf); if (f->pos>=len) return 0; if (n>len-f->pos) n=len-f->pos;
    memcpy(b,buf+f->pos,n); f->pos+=n; return (int)n;
}
static int rd_pcmd(struct file *f, void *b, size_t n){
    struct task *t=pid_task(f->ino); if(!t) return 0;
    uint32_t len=strlen(t->name)+1; if (f->pos>=len) return 0; if (n>len-f->pos) n=len-f->pos;
    memcpy(b,t->name+f->pos,n); f->pos+=n; return (int)n;
}
static const struct fops ops_pstat={rd_pstat,NULL,NULL,NULL,NULL};
static const struct fops ops_pcmd={rd_pcmd,NULL,NULL,NULL,NULL};

static void kill_children(struct inode *d){
    while (d->child){ struct inode *c=d->child; d->child=c->next; if (c->type==T_DIR) kill_children(c); if (c->nopen>0) c->unlinked=1; else kfree(c); }
}
static struct inode *mk(struct inode *dir, const char *name, int type, const struct fops *ops, void *priv){
    struct inode *n=kzalloc(sizeof *n); if(!n) return NULL;
    strncpy(n->name,name,31); n->type=type; n->mode=type==T_DIR?0555:0444; n->ops=ops; n->priv=priv; n->mtime=unix_now(); n->parent=dir; n->next=NULL;
    if (!dir->child) dir->child=n; else { struct inode *l=dir->child; while(l->next) l=l->next; l->next=n; }
    return n;
}
static void drop_entry(struct inode *dir, struct inode *n){
    if (dir->child==n) dir->child=n->next; else { struct inode *c=dir->child; while(c->next!=n) c=c->next; c->next=n->next; }
    if (n->type==T_DIR) kill_children(n);
    if (n->nopen>0) n->unlinked=1; else kfree(n);
}
void proc_refresh(void){
    if (!proc_root) return;
    /* remove dirs for dead pids, create for new */
    for (struct inode *c=proc_root->child, *nx; c; c=nx){
        nx=c->next;
        if (c->type==T_DIR && c->name[0]>='0' && c->name[0]<='9' && !task_find((int)c->priv)) drop_entry(proc_root,c);
    }
    for (int i=1;i<NTASK;i++){
        struct task *t=tasks[i]; if(!t || t->state==T_UNUSED) continue;
        char nm[16]; ksnprintf(nm,sizeof nm,"%d",t->pid);
        int have=0; for (struct inode *c=proc_root->child;c;c=c->next) if (!strcmp(c->name,nm)){ have=1; c->uid=t->g->euid; c->gid=t->g->egid; break; }
        if (!have){
            struct inode *d=mk(proc_root,nm,T_DIR,NULL,(void*)t->pid); if (d){ d->uid=t->g->euid; d->gid=t->g->egid; }
            mk(d,"stat",T_REG,&ops_pstat,(void*)t->pid); mk(d,"cmdline",T_REG,&ops_pcmd,(void*)t->pid); mk(d,"comm",T_REG,&ops_pcmd,(void*)t->pid);
        }
    }
    /* /proc/self */
    struct inode *self=NULL; for (struct inode *c=proc_root->child;c;c=c->next) if (!strcmp(c->name,"self")) self=c;
    char t[16]; ksnprintf(t,sizeof t,"%d",current?current->pid:0);
    if (!self){ self=mk(proc_root,"self",T_LNK,NULL,NULL); self->mode=0777; }
    if (self->data) kfree(self->data);
    self->data=kmalloc(16); strcpy((char*)self->data,t); self->size=strlen(t); self->cap=16;
}
void proc_init(void){
    proc_root=vfs_lookup("/proc",NULL); if(!proc_root) return;
    mk(proc_root,"meminfo",T_REG,&ops_meminfo,NULL); mk(proc_root,"uptime",T_REG,&ops_uptime,NULL);
    mk(proc_root,"version",T_REG,&ops_version,NULL); mk(proc_root,"cpuinfo",T_REG,&ops_cpuinfo,NULL);
    mk(proc_root,"mounts",T_REG,&ops_mounts,NULL); mk(proc_root,"stat",T_REG,&ops_stat,NULL);
    { struct inode *nd=mk(proc_root,"net",T_DIR,NULL,NULL); mk(nd,"dev",T_REG,&ops_netdev,NULL); mk(nd,"route",T_REG,&ops_netroute,NULL); mk(nd,"nex",T_REG,&ops_nexnet,NULL); }
    mk(proc_root,"pci",T_REG,&ops_pci,NULL); mk(proc_root,"cmdline",T_REG,&ops_cmdline,NULL); { struct inode *sq=mk(proc_root,"sysrq-trigger",T_REG,&ops_sysrq,NULL); if (sq) sq->mode=0200; }
    { struct inode *ad=mk(proc_root,"acpi",T_DIR,NULL,NULL); mk(ad,"battery",T_REG,&ops_acpi_battery,NULL); mk(ad,"ac",T_REG,&ops_acpi_ac,NULL); mk(ad,"thermal",T_REG,&ops_acpi_thermal,NULL); mk(ad,"devices",T_REG,&ops_acpi_devices,NULL); }
    mk(proc_root,"loadavg",T_REG,&ops_loadavg,NULL); mk(proc_root,"filesystems",T_REG,&ops_filesystems,NULL);
}
int do_mount(const char *src, const char *tgt, const char *type){
    (void)src;
    struct inode *n=vfs_lookup(tgt,current->g->cwd); if(!n) return -ENOENT;
    if (!strcmp(type,"proc")||!strcmp(type,"tmpfs")||!strcmp(type,"sysfs")||!strcmp(type,"devtmpfs")||!strcmp(type,"devpts")||!strcmp(type,"")||!strcmp(type,"cgroup")||!strcmp(type,"cgroup2")||!strcmp(type,"mqueue")) return 0;
    return -ENODEV;
}
