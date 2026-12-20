#include "kernel.h"

struct task *tasks[NTASK];
uint32_t avenrun[3]; uint32_t ctxt_switches;                          /* load average (11-bit fixed point) and context switch count */
void loadavg_tick(void){
    static const uint32_t ex[3]={1884,2014,2037};                       /* e^(-5s/1min), /5min, /15min */
    uint32_t n=0; for (int i=1;i<NTASK;i++){ struct task *t=tasks[i]; if (t && t->state==T_RUN) n++; }
    n<<=11;
    for (int k=0;k<3;k++) avenrun[k]=(avenrun[k]*ex[k]+n*(2048-ex[k]))>>11;
}
struct task *current;
int poll_chan;
static int next_pid=1;
extern void forkret(void), ktramp(void);
extern void switch_to(uint32_t *old, uint32_t new_esp);

void sched_init(void){
    struct task *t=kzalloc(sizeof *t);
    t->pid=0; t->state=T_RUN; t->pd=kernel_pd; strcpy(t->name,"idle");
    t->g=kzalloc(sizeof *t->g); t->g->nthr=1; t->g->leader=t;
    tasks[0]=t; current=t;
}
static struct task *task_alloc(void){
    for (int i=1;i<NTASK;i++) if (!tasks[i]){
        struct task *t=kzalloc(sizeof *t); if(!t) return NULL;
        t->kstack=kmalloc(KSTACK); if(!t->kstack){ kfree(t); return NULL; }
        t->pid=next_pid++; t->pd=kernel_pd; t->state=T_UNUSED; t->start_tick=ticks;
        t->g=kzalloc(sizeof *t->g); if(!t->g){ kfree(t->kstack); kfree(t); return NULL; }
        t->tgid=t->pid; t->g->nthr=1; t->g->leader=t;
        t->pgid=t->pid; t->sid=t->pid; t->g->umask=022; t->g->mmap_top=0x70000000u;
        tasks[i]=t; return t;
    }
    return NULL;
}
void schedule(void){
    uint32_t fl=irq_save();
    for (int i=1;i<NTASK;i++){
        struct task *t=tasks[i]; if (!t) continue;
        if (t->state==T_ZOMBIE && t->pid!=t->tgid && t!=current){ kfree(t->kstack); kfree(t); tasks[i]=NULL; continue; }   /* finished thread: nobody waits for it */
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
        ctxt_switches++;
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
    for (int i=0;i<NOFILE;i++) if(!current->g->fds[i]){ current->g->fds[i]=f; current->g->cloexec&=~(1ull<<i); return i; }
    return -EMFILE;
}
/* clone/fork/pthread_create. Without CLONE_THREAD the child is a new process (private copy of the address space and of
   the fd table); with CLONE_VM|CLONE_THREAD it is a thread of the calling process: same page directory, same fd table,
   signal actions, cwd, brk and mmap area (struct grp), but its own kernel stack, TLS, signal mask and tid. */
#define CLONE_VM            0x00000100u
#define CLONE_THREAD        0x00010000u
#define CLONE_SETTLS        0x00080000u
#define CLONE_PARENT_SETTID 0x00100000u
#define CLONE_CHILD_CLEARTID 0x00200000u
#define CLONE_CHILD_SETTID  0x01000000u
int do_clone(struct regs *r, uint32_t flags, uint32_t newsp, uint32_t ptid, uint32_t tls, uint32_t ctid){
    int thread=(flags&CLONE_THREAD) && (flags&CLONE_VM);
    struct task *c=task_alloc(); if(!c) return -ENOMEM;
    if (thread){
        kfree(c->g); c->g=current->g; c->g->nthr++;
        c->pd=current->pd; c->tgid=current->tgid; c->ppid=current->ppid;
        if (current->g->exiting){ c->g->nthr--; for(int i=0;i<NTASK;i++) if(tasks[i]==c) tasks[i]=NULL; kfree(c->kstack); kfree(c); return -EAGAIN; }
    } else {
        c->pd=vmm_clone(current->pd);
        if (!c->pd){ for(int i=0;i<NTASK;i++) if(tasks[i]==c) tasks[i]=NULL; kfree(c->g); kfree(c->kstack); kfree(c); return -ENOMEM; }
        c->ppid=current->tgid;
        struct grp *g=c->g, *og=current->g;
        g->uid=og->uid; g->euid=og->euid; g->suid=og->suid; g->gid=og->gid; g->egid=og->egid; g->sgid=og->sgid;
        g->ngroups=og->ngroups; memcpy(g->groups,og->groups,sizeof g->groups);
        g->brk=og->brk; g->brk_start=og->brk_start; g->cwd=og->cwd; g->mmap_top=og->mmap_top; g->umask=og->umask; g->cloexec=og->cloexec;
        memcpy(g->sa,og->sa,sizeof g->sa);
        for (int i=0;i<NOFILE;i++) if ((g->fds[i]=og->fds[i])) file_get(g->fds[i]);
    }
    c->pgid=current->pgid; c->sid=current->sid; c->ctty=current->ctty; c->tls_base=current->tls_base;
    c->sigmask=current->sigmask;
    strcpy(c->name,current->name);
    if (thread){
        if ((flags&CLONE_SETTLS) && uptr_ok((void*)tls,16)) c->tls_base=((uint32_t*)tls)[1];
        if ((flags&CLONE_CHILD_CLEARTID) && ctid) c->clear_tid=ctid;
        if ((flags&CLONE_CHILD_SETTID) && uptr_ok((void*)ctid,4)) *(int*)ctid=c->pid;
    }
    if ((flags&CLONE_PARENT_SETTID) && uptr_ok((void*)ptid,4)) *(int*)ptid=c->pid;
    struct regs *cr=(struct regs*)(c->kstack+KSTACK-sizeof(struct regs));
    *cr=*r; cr->eax=0; if (newsp) cr->useresp=newsp;
    uint32_t *sp=(uint32_t*)cr;
    *--sp=(uint32_t)forkret; *--sp=0; *--sp=0; *--sp=0; *--sp=0;
    c->esp=(uint32_t)sp; c->state=T_RUN;
    return c->pid;
}
int do_fork(struct regs *r){ return do_clone(r,0x11,0,0,0,0); }

/* wake futex waiters of this address space; used by thread exit (CLONE_CHILD_CLEARTID) and by FUTEX_WAKE */
int futex_wake_addr(uint32_t *pd, uint32_t addr, int count, uint32_t bits){
    int n=0;
    for (int i=1;i<NTASK && n<count;i++){
        struct task *t=tasks[i];
        if (t && t->fut_addr==addr && t->pd==pd && !t->fut_woken && (t->fut_bits&bits)){
            t->fut_woken=1; if (t->state==T_SLEEP){ t->state=T_RUN; t->wake_tick=0; } n++;
        }
    }
    return n;
}

/* the last thread of a process finished: release the shared resources and tell the parent */
static void process_finish(struct task *me){
    struct grp *g=me->g; struct task *leader=g->leader;
    if (leader->pid==1) panicf("Attempted to kill init! exitcode=0x%08x",(uint32_t)g->gexit);
    console_owner_exit(leader->pid);
    for (int i=0;i<NOFILE;i++) if (g->fds[i]){ file_put(g->fds[i]); g->fds[i]=NULL; }
    if (me->pd!=kernel_pd){ uint32_t *old=me->pd; me->pd=kernel_pd; load_cr3((uint32_t)kernel_pd); vmm_free(old); }
    leader->pd=kernel_pd;
    struct task *init=NULL, *parent=NULL;
    for (int i=1;i<NTASK;i++) if (tasks[i]){ if(tasks[i]->pid==1) init=tasks[i]; if(tasks[i]->pid==leader->ppid) parent=tasks[i]; }
    for (int i=1;i<NTASK;i++) if (tasks[i] && tasks[i]->ppid==leader->pid && tasks[i]!=leader) tasks[i]->ppid=1;
    leader->exit_code=g->gexit; leader->state=T_ZOMBIE; me->state=T_ZOMBIE;
    if (!parent) parent=init;
    if (parent){ wakeup(parent->g->leader); if (parent->g->sa[17].handler>1) send_sig(parent->g->leader,17); }
    if (init) wakeup(init->g->leader);
}
/* one thread finishes. Interrupts are off. */
static void thread_end(void){
    struct task *me=current; struct grp *g=me->g;
    if (me->clear_tid){
        uint32_t a=me->clear_tid; me->clear_tid=0;
        if (uptr_ok((void*)a,4)){ *(int*)a=0; futex_wake_addr(me->pd,a,0x7fffffff,~0u); }
    }
    me->fut_addr=0;
    g->nthr--;
    if (g->nthr>0){ me->state=T_ZOMBIE; schedule(); panic("zombie thread scheduled"); }
    process_finish(me);
    schedule();
    panic("zombie scheduled");
}
/* exit_group / fatal signal / exit() of a single-threaded process: the whole process ends */
void do_exit_status(int status){
    asm volatile("cli");
    struct grp *g=current->g;
    if (!g->exiting){
        g->exiting=1; g->gexit=status;
        for (int i=1;i<NTASK;i++){
            struct task *t=tasks[i];
            if (t && t!=current && t->g==g && t->state!=T_ZOMBIE){ t->killed=1; t->kill_sig=9; if (t->state==T_SLEEP){ t->state=T_RUN; t->wake_tick=0; } }
        }
    }
    thread_end();
    for(;;);
}
void do_exit(int code){ do_exit_status((code&0xFF)<<8); }
void do_exit_sig(int sig){ do_exit_status(sig&0x7F); }
/* SYS_exit: ends only the calling thread (the process ends with its last thread) */
void do_thread_exit(int code){
    asm volatile("cli");
    if (current->g->nthr<=1) do_exit(code);
    if (!current->g->exiting) current->g->gexit=(code&0xFF)<<8;
    thread_end();
    for(;;);
}
struct task *task_leader(int pid){ struct task *t=task_find(pid); return t?t->g->leader:NULL; }

int do_waitpid(int pid, int *status, int opts){
    struct task *me=current->g->leader;
    for (;;){
        uint32_t fl=irq_save();
        int has=0;
        for (int i=1;i<NTASK;i++){
            struct task *t=tasks[i];
            if (!t || t->pid!=t->tgid || t->ppid!=me->pid) continue;
            if (pid>0 && t->pid!=pid) continue;
            if (pid==0 && t->pgid!=current->pgid) continue;
            if (pid<-1 && t->pgid!=-pid) continue;
            has=1;
            if (t->state==T_ZOMBIE && t->g->nthr==0){
                int p=t->pid; if (status) *status=t->exit_code;
                kfree(t->g); kfree(t->kstack); kfree(t); tasks[i]=NULL;
                irq_restore(fl); return p;
            }
        }
        if (!has){ irq_restore(fl); return -ECHILD; }
        if (opts&1){ irq_restore(fl); return 0; }
        if (sig_pending(current)){ irq_restore(fl); return -EINTR; }
        sleep_on(me);
        irq_restore(fl);
    }
}
int do_kill(int pid){ return do_kill_sig(pid,9); }

static void schedule_yield(void){ uint32_t fl=irq_save(); current->state=T_RUN; schedule(); irq_restore(fl); }
/* ---------------- ELF loader + execve ---------------- */
struct ehdr { uint8_t id[16]; uint16_t type, machine; uint32_t version, entry, phoff, shoff, flags; uint16_t ehsize, phentsize, phnum, shentsize, shnum, shstrndx; };
struct phdr { uint32_t type, offset, vaddr, paddr, filesz, memsz, flags, align; };
static uint32_t elf_phdr_addr, elf_phnum, elf_phent;

static uint8_t elf_ph_raw[16*32]; static uint32_t elf_ph_len;   /* copy of the program headers, for linkers (tcc) that do not map them */
int elf_load(const char *path, uint32_t **pd_out, uint32_t *entry, uint32_t *brk){
    struct inode *n=vfs_lookup(path,current?current->g->cwd:NULL);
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
    struct inode *xi=vfs_lookup(path,current?current->g->cwd:NULL);          /* the file being executed */
    if (xi && (xi->type==T_DIR || vfs_access(xi,1))) return -EACCES;
    /* "#!" scripts */
    struct inode *sn=vfs_lookup(pbuf,current?current->g->cwd:NULL);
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
    { struct inode *ii=vfs_lookup(pbuf,current?current->g->cwd:NULL); if (ii && vfs_access(ii,1)) return -EACCES; }
    int is_script=strcmp(pbuf,path)!=0;
    uint32_t nuid=current->g->uid, neuid=current->g->euid, ngid=current->g->gid, negid=current->g->egid;
    if (!is_script && xi){                                      /* setuid / setgid executables (not honoured for scripts, as on Linux) */
        if (xi->mode&S_ISUID) neuid=xi->uid;
        if ((xi->mode&S_ISGID) && (xi->mode&0010)) negid=xi->gid;
    }
    uint32_t *pd, entry, brk;
    int e=elf_load(pbuf,&pd,&entry,&brk); if (e) return e;
    if (current->g->nthr>1){      /* execve in a multi-threaded process: the other threads are destroyed first */
        if (current->pid!=current->tgid){ vmm_free(pd); return -ENOSYS; }
        struct grp *g=current->g; g->exiting=1;
        for (int i=1;i<NTASK;i++){ struct task *t=tasks[i]; if (t && t!=current && t->g==g && t->state!=T_ZOMBIE){ t->killed=1; t->kill_sig=9; if (t->state==T_SLEEP){ t->state=T_RUN; t->wake_tick=0; } } }
        while (g->nthr>1) schedule_yield();
        g->exiting=0; g->gexit=0;
    }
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
    uint32_t aux[] = { AT_PHDR,phdr, AT_PHENT,phent, AT_PHNUM,phnum, AT_PAGESZ,4096, AT_ENTRY,entry, AT_UID,nuid, AT_EUID,neuid, AT_GID,ngid, AT_EGID,negid, AT_SECURE,(neuid!=nuid||negid!=ngid),  AT_RANDOM,rndp, AT_NULL,0 };
    int nw=1+argc+1+envc+1+(int)(sizeof aux/4);
    sp-=nw*4; sp&=~15u;
    uint32_t words[200]; int w=0;
    words[w++]=argc; for (int i=0;i<argc;i++) words[w++]=aptr[i]; words[w++]=0;
    for (int i=0;i<envc;i++) words[w++]=eptr[i]; words[w++]=0;
    for (unsigned i=0;i<sizeof aux/4;i++) words[w++]=aux[i];
    copy_to_pd(pd,sp,words,w*4);
    current->g->euid=neuid; current->g->egid=negid; current->g->suid=neuid; current->g->sgid=negid;   /* saved ids follow the effective ids */
    uint32_t *old=current->pd;
    current->pd=pd; load_cr3((uint32_t)pd);
    if (old!=kernel_pd) vmm_free(old);
    current->g->brk=brk; current->g->brk_start=brk; current->g->mmap_top=0x70000000u; current->tls_base=0; gdt_set_tls(0);
    memset(current->g->sa,0,sizeof current->g->sa); current->sigpend=0;
    for (int i=0;i<NOFILE;i++) if ((current->g->cloexec>>i)&1){ if(current->g->fds[i]){ file_put(current->g->fds[i]); current->g->fds[i]=NULL; } }
    current->g->cloexec=0;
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
