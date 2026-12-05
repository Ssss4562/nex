/* futex(2): enough for musl pthreads (mutex, cond, rwlock, semaphore, barrier, once, join).
   Waiters are keyed by (page directory, user address), so it works for threads of one process. The kernel is not
   preemptible while it runs, so the wait queue needs no lock: the value check and the sleep are atomic.        */
#include "kernel.h"

int futex_wake_addr(uint32_t *pd, uint32_t addr, int count, uint32_t bits);
int do_futex64(uint32_t uaddr, int op, uint32_t val, uint32_t timeout, uint32_t uaddr2, uint32_t val3, int ts64);

#define FUTEX_WAIT 0
#define FUTEX_WAKE 1
#define FUTEX_REQUEUE 3
#define FUTEX_CMP_REQUEUE 4
#define FUTEX_WAKE_OP 5
#define FUTEX_WAIT_BITSET 9
#define FUTEX_WAKE_BITSET 10
#define FUTEX_CLOCK_REALTIME 256

/* timeout in 10 ms ticks; 'abs' = timespec holds an absolute time on CLOCK_MONOTONIC (or REALTIME) */
static int read_timeout(uint32_t uts, int ts64, int is_abs, int realtime, uint32_t *ticks_out){
    uint32_t len=ts64?16:8;
    if (!uptr_ok((void*)uts,len)) return -EFAULT;
    int32_t sec; int32_t nsec; uint32_t *w=(uint32_t*)uts;
    if (ts64){ if (w[1] || (int32_t)w[0]<0) { sec=0x3fffffff; if ((int32_t)w[1]<0) sec=-1; } else sec=(int32_t)w[0]; nsec=(int32_t)w[2]; }
    else { sec=(int32_t)w[0]; nsec=(int32_t)w[1]; }
    if (nsec<0 || nsec>=1000000000) return -EINVAL;
    /* work in ticks of 10 ms with 32-bit arithmetic only (no libgcc in the kernel) */
    int32_t t;
    if (is_abs){
        int32_t nows = realtime ? (int32_t)unix_now() : (int32_t)(ticks/100);
        int32_t nowt = (int32_t)(ticks%100);
        int32_t ds = sec-nows;
        if (ds>4000000) ds=4000000; if (ds<-4000000) ds=-4000000;
        t = ds*100 + (int32_t)((nsec+9999999)/10000000) - nowt;
    } else {
        if (sec>4000000) sec=4000000;
        t = sec*100 + (int32_t)((nsec+9999999)/10000000);
    }
    if (t<0) t=0;
    *ticks_out=(uint32_t)t; return 0;
}

static int futex_wait(uint32_t uaddr, uint32_t val, int has_to, uint32_t to_ticks, uint32_t bits){
    if ((uaddr&3) || !uptr_ok((void*)uaddr,4)) return -EFAULT;
    if (!bits) return -EINVAL;
    uint32_t fl=irq_save();
    if (*(volatile uint32_t*)uaddr!=val){ irq_restore(fl); return -EAGAIN; }
    uint32_t deadline = has_to ? ticks+to_ticks : 0;
    if (has_to && !deadline) deadline=1;
    current->fut_addr=uaddr; current->fut_bits=bits; current->fut_woken=0;
    int ret;
    for (;;){
        if (current->fut_woken){ ret=0; break; }
        if (sig_pending(current)){ ret=-EINTR; break; }
        if (has_to && (int32_t)(ticks-deadline)>=0){ ret=-ETIMEDOUT; break; }
        current->wchan=&current->fut_woken; current->wake_tick=has_to?deadline:0; current->state=T_SLEEP;
        schedule();
        current->wchan=NULL; current->wake_tick=0;
    }
    current->fut_addr=0; current->fut_woken=0;
    irq_restore(fl);
    return ret;
}

/* move up to 'nreq' waiters from addr1 to addr2 (a waiter just changes the address it is waiting on) */
static int futex_requeue(uint32_t a1, uint32_t a2, int nwake, int nreq){
    int woken=futex_wake_addr(current->pd,a1,nwake,~0u), moved=0;
    for (int i=1;i<NTASK && moved<nreq;i++){
        struct task *t=tasks[i];
        if (t && t->fut_addr==a1 && t->pd==current->pd && !t->fut_woken){ t->fut_addr=a2; moved++; }
    }
    return woken+moved;
}

static int futex_wake_op(uint32_t a1, int nwake1, uint32_t a2, int nwake2, uint32_t encoded){
    int op=(encoded>>28)&7, cmp=(encoded>>24)&15;
    int oparg=(int)(encoded<<8)>>20, cmparg=(int)(encoded<<20)>>20;
    if (encoded&(8u<<28)){ oparg=1<<oparg; op&=7; }
    if ((a2&3) || !uptr_ok((void*)a2,4)) return -EFAULT;
    int old=*(volatile int*)a2, nv;
    switch (op){ case 0: nv=oparg; break; case 1: nv=old+oparg; break; case 2: nv=old|oparg; break; case 3: nv=old&~oparg; break; case 4: nv=old^oparg; break; default: return -ENOSYS; }
    *(volatile int*)a2=nv;
    int n=futex_wake_addr(current->pd,a1,nwake1,~0u), ok;
    switch (cmp){ case 0: ok=old==cmparg; break; case 1: ok=old!=cmparg; break; case 2: ok=old<cmparg; break; case 3: ok=old<=cmparg; break; case 4: ok=old>cmparg; break; case 5: ok=old>=cmparg; break; default: return -ENOSYS; }
    if (ok) n+=futex_wake_addr(current->pd,a2,nwake2,~0u);
    return n;
}

int do_futex(uint32_t uaddr, int op, uint32_t val, uint32_t timeout, uint32_t uaddr2, uint32_t val3){
    return do_futex64(uaddr,op,val,timeout,uaddr2,val3,0);
}
int do_futex64(uint32_t uaddr, int op, uint32_t val, uint32_t timeout, uint32_t uaddr2, uint32_t val3, int ts64){
    int cmd=op&~(128|FUTEX_CLOCK_REALTIME), rt=(op&FUTEX_CLOCK_REALTIME)!=0;
    uint32_t tt=0; int has_to=0;
    switch (cmd){
    case FUTEX_WAIT: case FUTEX_WAIT_BITSET:
        if (timeout){ int e=read_timeout(timeout,ts64,cmd==FUTEX_WAIT_BITSET,rt,&tt); if (e) return e; has_to=1; }
        return futex_wait(uaddr,val,has_to,tt,cmd==FUTEX_WAIT?~0u:val3);
    case FUTEX_WAKE: case FUTEX_WAKE_BITSET:
        if ((uaddr&3) || !uptr_ok((void*)uaddr,4)) return -EFAULT;
        if ((int)val<0) val=0x7fffffff;
        return futex_wake_addr(current->pd,uaddr,(int)val,cmd==FUTEX_WAKE?~0u:val3);
    case FUTEX_REQUEUE:
        if ((uaddr&3)||(uaddr2&3)||!uptr_ok((void*)uaddr,4)||!uptr_ok((void*)uaddr2,4)) return -EFAULT;
        return futex_requeue(uaddr,uaddr2,(int)val,(int)timeout);
    case FUTEX_CMP_REQUEUE:
        if ((uaddr&3)||(uaddr2&3)||!uptr_ok((void*)uaddr,4)||!uptr_ok((void*)uaddr2,4)) return -EFAULT;
        if (*(volatile uint32_t*)uaddr!=val3) return -EAGAIN;
        return futex_requeue(uaddr,uaddr2,(int)val,(int)timeout);
    case FUTEX_WAKE_OP:
        if ((uaddr&3) || !uptr_ok((void*)uaddr,4)) return -EFAULT;
        return futex_wake_op(uaddr,(int)val,uaddr2,(int)timeout,val3);
    default: return -ENOSYS;
    }
}
