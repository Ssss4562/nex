#include "kernel.h"

struct task *tasks[NTASK];
struct task *current;
int poll_chan;
static int next_pid=1;
extern void forkret(void), ktramp(void);
extern void switch_to(uint32_t *old, uint32_t new_esp);

void sched_init(void){
    struct task *t=kzalloc(sizeof *t);
    t->pid=0; t->state=T_RUN; t->pd=kernel_pd; strcpy(t->name,"idle");
    tasks[0]=t; current=t;
}
static struct task *task_alloc(void){
    for (int i=1;i<NTASK;i++) if (!tasks[i]){
        struct task *t=kzalloc(sizeof *t); if(!t) return NULL;
        t->kstack=kmalloc(KSTACK); if(!t->kstack){ kfree(t); return NULL; }
        t->pid=next_pid++; t->pd=kernel_pd; t->state=T_UNUSED; t->start_tick=ticks;
        t->pgid=t->pid; t->sid=t->pid; t->umask=022; t->mmap_top=0x70000000u;
        tasks[i]=t; return t;
    }
    return NULL;
}
void schedule(void){
    uint32_t fl=irq_save();
    for (int i=1;i<NTASK;i++){
        struct task *t=tasks[i]; if (!t) continue;
        if (t->state==T_SLEEP && t->wake_tick && (int32_t)(ticks-t->wake_tick)>=0){ t->state=T_RUN; t->wake_tick=0; }
        if (t->alarm_tick && (int32_t)(ticks-t->alarm_tick)>=0){ t->alarm_tick=t->alarm_int?ticks+t->alarm_int:0; send_sig(t,14); }
    }
    int pi=0; for (int i=0;i<NTASK;i++) if (tasks[i]==current){ pi=i; break; }
    struct task *next=NULL;
    for (int k=1;k<=NTASK;k++){
        struct task *t=tasks[(pi+k)%NTASK];
        if (t && t->pid>0 && t->state==T_RUN){ next=t; break; }
    }
    if (!next) next=tasks[0];
    if (next!=current){
        struct task *prev=current; current=next;
        if (next->kstack) tss_set_stack((uint32_t)next->kstack+KSTACK);
        gdt_set_tls(next->tls_base);
        load_cr3((uint32_t)next->pd);
        switch_to(&prev->esp,next->esp);
    }
    irq_restore(fl);
}
void sleep_on(void *chan){
    uint32_t fl=irq_save();
    current->wchan=chan; current->state=T_SLEEP;
    schedule();
    current->wchan=NULL;
    irq_restore(fl);
}
void wakeup(void *chan){
    uint32_t fl=irq_save();
    for (int i=1;i<NTASK;i++){
        struct task *t=tasks[i];
        if (t && t->state==T_SLEEP && t->wchan && (t->wchan==chan || t->wchan==&poll_chan)){ t->state=T_RUN; t->wake_tick=0; }
    }
    irq_restore(fl);
}
void sleep_ticks(uint32_t n){
    uint32_t fl=irq_save();
    if (!sig_pending(current)){
        current->wake_tick=ticks+n; current->wchan=NULL; current->state=T_SLEEP;
        schedule();
    }
    irq_restore(fl);
}
int task_kthread(void (*fn)(void), const char *name){
    struct task *t=task_alloc(); if(!t) return -1;
    strncpy(t->name,name,15);
    uint32_t *sp=(uint32_t*)(t->kstack+KSTACK);
    *--sp=(uint32_t)ktramp; *--sp=0; *--sp=(uint32_t)fn; *--sp=0; *--sp=0;
    t->esp=(uint32_t)sp; t->state=T_RUN; return t->pid;
}
int fd_alloc(struct file *f){
    for (int i=0;i<NOFILE;i++) if(!current->fds[i]){ current->fds[i]=f; current->cloexec&=~(1ull<<i); return i; }
    return -EMFILE;
}
/* clone/fork: child stack override when newsp != 0 */
int do_clone(struct regs *r, uint32_t newsp){
    struct task *c=task_alloc(); if(!c) return -ENOMEM;
    c->pd=vmm_clone(current->pd);
    if (!c->pd){ for(int i=0;i<NTASK;i++) if(tasks[i]==c) tasks[i]=NULL; kfree(c->kstack); kfree(c); return -ENOMEM; }
    c->ppid=current->pid; c->brk=current->brk; c->brk_start=current->brk_start; c->cwd=current->cwd;
    c->pgid=current->pgid; c->sid=current->sid; c->ctty=current->ctty; c->tls_base=current->tls_base; c->mmap_top=current->mmap_top;
    c->umask=current->umask; c->cloexec=current->cloexec; c->sigmask=current->sigmask;
    memcpy(c->sa,current->sa,sizeof c->sa);
    strcpy(c->name,current->name);
    for (int i=0;i<NOFILE;i++) if ((c->fds[i]=current->fds[i])) file_get(c->fds[i]);
    struct regs *cr=(struct regs*)(c->kstack+KSTACK-sizeof(struct regs));
    *cr=*r; cr->eax=0; if (newsp) cr->useresp=newsp;
    uint32_t *sp=(uint32_t*)cr;
    *--sp=(uint32_t)forkret; *--sp=0; *--sp=0; *--sp=0; *--sp=0;
    c->esp=(uint32_t)sp; c->state=T_RUN;
    return c->pid;
}
int do_fork(struct regs *r){ return do_clone(r,0); }

void do_exit_status(int status){
    asm volatile("cli");
    console_owner_exit(current->pid);
    for (int i=0;i<NOFILE;i++) if (current->fds[i]){ file_put(current->fds[i]); current->fds[i]=NULL; }
    if (current->pd!=kernel_pd){ uint32_t *old=current->pd; current->pd=kernel_pd; load_cr3((uint32_t)kernel_pd); vmm_free(old); }
    struct task *init=NULL, *parent=NULL;
    for (int i=1;i<NTASK;i++) if (tasks[i]){ if(tasks[i]->pid==1) init=tasks[i]; if(tasks[i]->pid==current->ppid) parent=tasks[i]; }
    for (int i=1;i<NTASK;i++) if (tasks[i] && tasks[i]->ppid==current->pid) tasks[i]->ppid=1;
    current->exit_code=status; current->state=T_ZOMBIE;
    if (!parent) parent=init;
    if (parent){ wakeup(parent); if (parent->sa[17].handler>1) send_sig(parent,17); }
    if (init) wakeup(init);
    schedule();
    panic("zombie scheduled");
}
void do_exit(int code){ do_exit_status((code&0xFF)<<8); }
void do_exit_sig(int sig){ do_exit_status(sig&0x7F); }

int do_waitpid(int pid, int *status, int opts){
    for (;;){
        uint32_t fl=irq_save();
        int has=0;
        for (int i=1;i<NTASK;i++){
            struct task *t=tasks[i];
            if (!t || t->ppid!=current->pid) continue;
            if (pid>0 && t->pid!=pid) continue;
            if (pid==0 && t->pgid!=current->pgid) continue;
            if (pid<-1 && t->pgid!=-pid) continue;
            has=1;
            if (t->state==T_ZOMBIE){
                int p=t->pid; if (status) *status=t->exit_code;
                kfree(t->kstack); kfree(t); tasks[i]=NULL;
                irq_restore(fl); return p;
            }
        }
        if (!has){ irq_restore(fl); return -ECHILD; }
        if (opts&1){ irq_restore(fl); return 0; }
        if (sig_pending(current)){ irq_restore(fl); return -EINTR; }
        sleep_on(current);
        irq_restore(fl);
    }
}
int do_kill(int pid){ return do_kill_sig(pid,9); }

/* ---------------- ELF loader + execve ---------------- */
struct ehdr { uint8_t id[16]; uint16_t type, machine; uint32_t version, entry, phoff, shoff, flags; uint16_t ehsize, phentsize, phnum, shentsize, shnum, shstrndx; };
struct phdr { uint32_t type, offset, vaddr, paddr, filesz, memsz, flags, align; };
static uint32_t elf_phdr_addr, elf_phnum, elf_phent;

static uint8_t elf_ph_raw[16*32]; static uint32_t elf_ph_len;   /* copy of the program headers, for linkers (tcc) that do not map them */
int elf_load(const char *path, uint32_t **pd_out, uint32_t *entry, uint32_t *brk){
    struct inode *n=vfs_lookup(path,current?current->cwd:NULL);
    if (!n) return -ENOENT;
    if (n->type!=T_REG || n->size<sizeof(struct ehdr)) return -ENOEXEC;
    if (!(n->mode&0111)) return -EACCES;
    struct ehdr *eh=(struct ehdr*)n->data;
    if (eh->id[0]!=0x7F||eh->id[1]!='E'||eh->id[2]!='L'||eh->id[3]!='F'||eh->machine!=3||eh->type!=2) return -ENOEXEC;
    uint32_t *pd=vmm_new_pd(); if(!pd) return -ENOMEM;
    uint32_t top=0; elf_phdr_addr=0;
    for (int i=0;i<eh->phnum;i++){
        struct phdr *ph=(struct phdr*)(n->data+eh->phoff+i*eh->phentsize);
        if (ph->type!=1) continue;
        if (ph->vaddr<USER_BASE || ph->vaddr+ph->memsz>=0x6F000000u || ph->offset+ph->filesz>n->size){ vmm_free(pd); return -ENOEXEC; }
        if (vmm_alloc_range(pd,ph->vaddr,ph->memsz)){ vmm_free(pd); return -ENOMEM; }
        if (ph->filesz) copy_to_pd(pd,ph->vaddr,n->data+ph->offset,ph->filesz);
        if (ph->vaddr+ph->memsz>top) top=ph->vaddr+ph->memsz;
        if (!elf_phdr_addr && eh->phoff>=ph->offset && eh->phoff<ph->offset+ph->filesz) elf_phdr_addr=ph->vaddr+(eh->phoff-ph->offset);
    }
    elf_phnum=eh->phnum; elf_phent=eh->phentsize; elf_ph_len=0;
    if (!elf_phdr_addr && eh->phnum<=16 && eh->phentsize<=32 && eh->phoff+eh->phnum*eh->phentsize<=n->size){ elf_ph_len=eh->phnum*eh->phentsize; memcpy(elf_ph_raw,n->data+eh->phoff,elf_ph_len); }
    *pd_out=pd; *entry=eh->entry; *brk=(top+PAGE_SIZE-1)&~0xFFFu;
    return 0;
}

#define AT_NULL 0
#define AT_PHDR 3
#define AT_PHENT 4
#define AT_PHNUM 5
#define AT_PAGESZ 6
#define AT_ENTRY 9
#define AT_UID 11
#define AT_EUID 12
#define AT_GID 13
#define AT_EGID 14
#define AT_SECURE 23
#define AT_RANDOM 25

int do_execve(const char *path, char **argv, char **envp, struct regs *r){
    static char kbuf[16384]; static char *kargv[64], *kenvp[64];
    int argc=0, envc=0, used=0;
    for (; argv && argc<63 && argv[argc]; argc++){
        int l=strlen(argv[argc])+1; if (used+l>(int)sizeof kbuf) return -E2BIG;
        memcpy(kbuf+used,argv[argc],l); kargv[argc]=kbuf+used; used+=l;
    }
    for (; envp && envc<63 && envp[envc]; envc++){
        int l=strlen(envp[envc])+1; if (used+l>(int)sizeof kbuf) return -E2BIG;
        memcpy(kbuf+used,envp[envc],l); kenvp[envc]=kbuf+used; used+=l;
    }
    char pbuf[128]; strncpy(pbuf,path,127); pbuf[127]=0;
    /* "#!" scripts */
    struct inode *sn=vfs_lookup(pbuf,current?current->cwd:NULL);
    static char sbuf[130], sarg[130], spath[130];
    if (sn && sn->type==T_REG && sn->size>2 && sn->data[0]=='#' && sn->data[1]=='!' && (sn->mode&0111)){
        int i=2; while (i<(int)sn->size && sn->data[i]==' ') i++;
        int k=0; while (i<(int)sn->size && sn->data[i]!='\n' && sn->data[i]!=' ' && k<127) sbuf[k++]=sn->data[i++]; sbuf[k]=0;
        while (i<(int)sn->size && sn->data[i]==' ') i++;
        int ka=0; while (i<(int)sn->size && sn->data[i]!='\n' && ka<127) sarg[ka++]=sn->data[i++]; sarg[ka]=0;
        /* argv = interp [arg] script args... */
        strncpy(spath,pbuf,127); spath[127]=0;
        char *nv[64]; int n=0; nv[n++]=sbuf; if (ka) nv[n++]=sarg; nv[n++]=spath;
        for (int j=1;j<argc && n<63;j++) nv[n++]=kargv[j];
        if (used+ (int)strlen(sbuf)+ka+ (int)strlen(pbuf)+4 < (int)sizeof kbuf){
            for (int j=0;j<n;j++) kargv[j]=nv[j]; argc=n;
            char tmp[128]; strcpy(tmp,sbuf); strncpy(pbuf,tmp,127);
        }
    }
    uint32_t *pd, entry, brk;
    int e=elf_load(pbuf,&pd,&entry,&brk); if (e) return e;
    uint32_t phdr=elf_phdr_addr, phnum=elf_phnum, phent=elf_phent;
    uint32_t stack_sz=0x100000;
    if (vmm_alloc_range(pd,USER_STACK_TOP-stack_sz,stack_sz)){ vmm_free(pd); return -ENOMEM; }
    uint32_t sp=USER_STACK_TOP-16, aptr[64], eptr[64];
    if (!phdr && elf_ph_len){ sp-=(elf_ph_len+15)&~15u; copy_to_pd(pd,sp,elf_ph_raw,elf_ph_len); phdr=sp; }
    uint8_t rnd[16]; for (int i=0;i<16;i++) rnd[i]=(uint8_t)(ticks*2654435761u>>(i&7))^(uint8_t)(i*37);
    sp-=16; uint32_t rndp=sp; copy_to_pd(pd,sp,rnd,16);
    for (int i=envc-1;i>=0;i--){ int l=strlen(kenvp[i])+1; sp-=l; copy_to_pd(pd,sp,kenvp[i],l); eptr[i]=sp; }
    for (int i=argc-1;i>=0;i--){ int l=strlen(kargv[i])+1; sp-=l; copy_to_pd(pd,sp,kargv[i],l); aptr[i]=sp; }
    sp&=~15u;
    uint32_t aux[] = { AT_PHDR,phdr, AT_PHENT,phent, AT_PHNUM,phnum, AT_PAGESZ,4096, AT_ENTRY,entry, AT_UID,0, AT_EUID,0, AT_GID,0, AT_EGID,0, AT_SECURE,0, AT_RANDOM,rndp, AT_NULL,0 };
    int nw=1+argc+1+envc+1+(int)(sizeof aux/4);
    sp-=nw*4; sp&=~15u;
    uint32_t words[200]; int w=0;
    words[w++]=argc; for (int i=0;i<argc;i++) words[w++]=aptr[i]; words[w++]=0;
    for (int i=0;i<envc;i++) words[w++]=eptr[i]; words[w++]=0;
    for (unsigned i=0;i<sizeof aux/4;i++) words[w++]=aux[i];
    copy_to_pd(pd,sp,words,w*4);
    uint32_t *old=current->pd;
    current->pd=pd; load_cr3((uint32_t)pd);
    if (old!=kernel_pd) vmm_free(old);
    current->brk=brk; current->brk_start=brk; current->mmap_top=0x70000000u; current->tls_base=0; gdt_set_tls(0);
    memset(current->sa,0,sizeof current->sa); current->sigpend=0;
    for (int i=0;i<NOFILE;i++) if ((current->cloexec>>i)&1){ if(current->fds[i]){ file_put(current->fds[i]); current->fds[i]=NULL; } }
    current->cloexec=0;
    const char *b=strrchr(pbuf,'/'); b=b?b+1:pbuf; strncpy(current->name,b,15);
#if CONFIG_BOOT_TRACE
    { static int nex; if (nex++<4) klogf("[exec] %s: entry %p, user stack %p, brk %p, %d args%s\n",pbuf,(void*)entry,(void*)sp,(void*)brk,argc,r?"":" (entering user mode directly)"); }
#endif
    if (r){ r->eip=entry; r->useresp=sp; r->eflags=0x202; r->cs=0x1B; r->ss=0x23; r->ds=r->es=r->fs=r->gs=0x23; r->edx=0; return 0; }
    user_mode_jump(entry,sp);
}

/* debug: task table (called from the idle loop during early boot) */
void sched_dump(void){
    for (int i=0;i<NTASK;i++){ struct task *t=tasks[i]; if (!t) continue;
        klogf("[wd] pid %d '%s' state %d cpu_ticks %u wchan %p wake %u\n",t->pid,t->name,t->state,t->cpu_ticks,t->wchan,t->wake_tick); }
}
