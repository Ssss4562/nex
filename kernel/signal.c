#include "kernel.h"

#define SIG_IGN 1
#define SA_NODEFER 0x40000000u
#define SA_RESETHAND 0x80000000u

struct sigframe {
    uint32_t pretcode; int sig; uint32_t pinfo, puc;
    uint8_t info[128];
    struct { uint32_t flags, link, ss_sp, ss_flags, ss_size; struct regs saved; uint32_t oldmask[2]; } uc;
};

static int default_ignored(int s){ return s==17||s==18||s==23||s==28||s==19||s==20||s==21||s==22; }

static void wake_task(struct task *t){
    if (t->state==T_SLEEP){ t->state=T_RUN; t->wake_tick=0; }
}
void send_sig(struct task *t, int sig){
    if (sig<=0 || sig>32 || t->state==T_ZOMBIE) return;
    if (sig==9){ t->killed=1; t->kill_sig=9; wake_task(t); return; }
    struct sigact *a=&t->g->sa[sig];
    if (a->handler==SIG_IGN) return;
    if (a->handler==0){
        if (default_ignored(sig)) return;
        t->killed=1; t->kill_sig=sig; wake_task(t); return;
    }
    t->sigpend|=1u<<sig;
    if (!(t->sigmask&(1u<<sig))) wake_task(t);
}
struct task *task_find(int pid){
    for (int i=0;i<NTASK;i++) if (tasks[i] && tasks[i]->pid==pid && tasks[i]->state!=T_UNUSED) return tasks[i];
    return NULL;
}
/* process-directed signal: deliver to one thread of the group that does not block it (the leader if possible) */
static void send_sig_proc(struct task *t, int sig){
    struct task *l=t->g->leader; struct task *pick=l;
    if (sig>0 && sig<=32 && l->g->nthr>1 && (l->sigmask&(1u<<sig)) && sig!=9)
        for (int i=1;i<NTASK;i++){ struct task *x=tasks[i]; if (x && x->g==l->g && x->state!=T_ZOMBIE && !(x->sigmask&(1u<<sig))){ pick=x; break; } }
    send_sig(pick,sig);
}
void kill_pgrp(int pgrp, int sig){
    for (int i=1;i<NTASK;i++) if (tasks[i] && tasks[i]->pid==tasks[i]->tgid && tasks[i]->pgid==pgrp && tasks[i]->state!=T_ZOMBIE) send_sig_proc(tasks[i],sig);
}
int do_kill_sig(int pid, int sig){
    if (sig<0||sig>32) return -EINVAL;
    int found=0;
    if (pid>0){
        struct task *t=task_leader(pid); if(!t||t->g->nthr==0) return -ESRCH;
        if (!cred_can_signal(t)) return -EPERM;
        if (pid==1 && sig!=0 && sig!=17) { /* init is protected from fatal signals */ if (t->g->sa[sig].handler==0) return 0; }
        if (sig) send_sig_proc(t,sig); return 0;
    }
    for (int i=1;i<NTASK;i++){
        struct task *t=tasks[i]; if(!t||t->pid!=t->tgid||t->state==T_ZOMBIE||t->pid==1||t->pd==kernel_pd) continue;
        int match = (pid==0) ? (t->pgid==current->pgid) : (pid==-1) ? (t->g!=current->g) : (t->pgid==-pid);
        if (match && cred_can_signal(t)){ found=1; if (sig) send_sig_proc(t,sig); }
    }
    return found?0:-ESRCH;
}
/* tkill / tgkill: signal one specific thread (tgid 0 = do not check the thread group) */
int do_tgkill(int tgid, int tid, int sig){
    if (sig<0||sig>32 || tid<=0) return -EINVAL;
    struct task *t=task_find(tid); if(!t||t->state==T_ZOMBIE) return -ESRCH;
    if (tgid>0 && t->tgid!=tgid) return -ESRCH;
    if (!cred_can_signal(t)) return -EPERM;
    if (sig) send_sig(t,sig);
    return 0;
}

void signal_deliver(struct regs *r){
    struct task *t=current;
    uint32_t pend=t->sigpend & ~t->sigmask;
    if (!pend) return;
    int sig=1; while (!(pend&(1u<<sig))) sig++;
    t->sigpend&=~(1u<<sig);
    struct sigact *a=&t->g->sa[sig];
    if (a->handler==0 || a->handler==SIG_IGN || !(a->flags&0x04000000)) return;
    uint32_t sp=(r->useresp-sizeof(struct sigframe))&~15u; sp-=4;
    if (!uptr_ok((void*)sp,sizeof(struct sigframe)+4)){ do_exit_sig(11); }
    struct sigframe *f=(struct sigframe*)sp;
    memset(f,0,sizeof *f);
    f->pretcode=a->restorer; f->sig=sig; f->pinfo=(uint32_t)f->info; f->puc=(uint32_t)&f->uc;
    f->info[0]=sig;
    f->uc.saved=*r; f->uc.oldmask[0]=t->sigmask;
    r->eip=a->handler; r->useresp=sp; r->eflags&=~0x400u;
    t->sigmask|=a->mask[0];
    if (!(a->flags&SA_NODEFER)) t->sigmask|=1u<<sig;
    if (a->flags&SA_RESETHAND) a->handler=0;
}
int sys_sigreturn_n(struct regs *r, int popped){
    struct sigframe *f=(struct sigframe*)(r->useresp-popped);
    if (!uptr_ok(f,sizeof *f)) do_exit_sig(11);
    struct regs s=f->uc.saved;
    s.cs=0x1B; s.ss=0x23; s.ds=s.es=s.fs=0x23;
    if ((s.gs&~3u)!=0x30) s.gs=0x23;
    s.eflags=(s.eflags&0xDD5)|0x202;
    s.int_no=r->int_no; s.err=r->err;
    current->sigmask=f->uc.oldmask[0]&~((1u<<9)|(1u<<19));
    int eax=(int)s.eax;
    *r=s;
    return eax;
}

int sys_sigreturn(struct regs *r){ return sys_sigreturn_n(r,4); }
int sys_sigreturn_old(struct regs *r){ return sys_sigreturn_n(r,8); }
