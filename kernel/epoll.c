/* epoll(7) and eventfd(2).
   An epoll instance is a file; each registered descriptor holds a reference on its open file (so a registration
   disappears once every other descriptor for that file is closed, as on Linux). Readiness is computed with the
   same file_poll() used by poll(2); sleepers wait on poll_chan, which every wakeup() also wakes.              */
#include "kernel.h"

#define EPOLLIN 1u
#define EPOLLPRI 2u
#define EPOLLOUT 4u
#define EPOLLERR 8u
#define EPOLLHUP 0x10u
#define EPOLLRDHUP 0x2000u
#define EPOLLEXCLUSIVE (1u<<28)
#define EPOLLWAKEUP (1u<<29)
#define EPOLLONESHOT (1u<<30)
#define EPOLLET (1u<<31)
#define EPOLL_CTL_ADD 1
#define EPOLL_CTL_DEL 2
#define EPOLL_CTL_MOD 3
#define MAX_WATCH 256

struct epitem { int fd; struct file *f; uint32_t events; uint32_t data_lo, data_hi; uint32_t last; int disabled; };
struct epoll { struct epitem *it; int n, cap; };
struct epevent { uint32_t events; uint32_t data_lo, data_hi; } __attribute__((packed));

static uint32_t ep_ready_mask(struct epitem *e){
    uint32_t m=(uint32_t)file_poll(e->f);
    uint32_t want=(e->events&(EPOLLIN|EPOLLPRI|EPOLLOUT|EPOLLRDHUP))|EPOLLERR|EPOLLHUP;
    if ((m&EPOLLHUP) && (e->events&EPOLLRDHUP)) m|=EPOLLRDHUP;
    return m&want;
}
static void ep_drop(struct epoll *ep, int i){
    file_put(ep->it[i].f);
    for (int k=i;k<ep->n-1;k++) ep->it[k]=ep->it[k+1];
    ep->n--;
}
static int ep_find(struct epoll *ep, int fd, struct file *f){
    for (int i=0;i<ep->n;i++) if (ep->it[i].fd==fd && ep->it[i].f==f) return i;
    return -1;
}
/* collect up to max ready events; returns the count. Drops registrations whose file has no other user left. */
static int ep_scan(struct epoll *ep, struct epevent *out, int max){
    int k=0;
    for (int i=0;i<ep->n && k<max;){
        struct epitem *e=&ep->it[i];
        if (e->f->ref<=1){ ep_drop(ep,i); continue; }
        i++;
        if (e->disabled) continue;
        uint32_t m=ep_ready_mask(e);
        uint32_t rep = (e->events&EPOLLET) ? (m&~e->last) : m;
        e->last=m;
        if (!rep) continue;
        out[k].events=rep; out[k].data_lo=e->data_lo; out[k].data_hi=e->data_hi; k++;
        if (e->events&EPOLLONESHOT) e->disabled=1;
    }
    return k;
}
static int ep_poll(struct file *f){
    struct epoll *ep=f->priv; struct epevent tmp[1];
    for (int i=0;i<ep->n;i++){ struct epitem *e=&ep->it[i]; if (!e->disabled && e->f->ref>1 && ep_ready_mask(e)) return POLLIN; }
    (void)tmp; return 0;
}
static void ep_close(struct file *f){
    struct epoll *ep=f->priv; if (!ep) return;
    for (int i=0;i<ep->n;i++) file_put(ep->it[i].f);
    kfree(ep->it); kfree(ep);
}
static const struct fops ep_ops={ .poll=ep_poll, .close=ep_close };

static struct epoll *ep_of(int fd, struct file **fout){
    struct file *f=(fd>=0&&fd<NOFILE)?current->g->fds[fd]:NULL;
    if (!f || f->ops!=&ep_ops) return NULL;
    *fout=f; return f->priv;
}
int sys_epoll_create(int flags){
    if (flags & ~0x80000) return -EINVAL;
    struct epoll *ep=kzalloc(sizeof *ep); if(!ep) return -ENOMEM;
    struct file *f=file_alloc(); if(!f){ kfree(ep); return -ENOMEM; }
    f->ops=&ep_ops; f->priv=ep; f->flags=O_RDONLY;
    int fd=fd_alloc(f); if (fd<0){ file_put(f); return fd; }
    if (flags&0x80000) current->g->cloexec|=1ull<<fd;
    return fd;
}
int sys_epoll_ctl(int epfd, int op, int fd, uint32_t uev){
    struct file *ef; struct epoll *ep=ep_of(epfd,&ef); if(!ep) return (epfd>=0&&epfd<NOFILE&&current->g->fds[epfd])?-EINVAL:-EBADF;
    struct file *tf=(fd>=0&&fd<NOFILE)?current->g->fds[fd]:NULL; if(!tf) return -EBADF;
    if (tf==ef) return -EINVAL;
    struct epevent ev={0,0,0};
    if (op!=EPOLL_CTL_DEL){ if(!uptr_ok((void*)uev,sizeof ev)) return -EFAULT; memcpy(&ev,(void*)uev,sizeof ev); }
    int i=ep_find(ep,fd,tf);
    switch (op){
    case EPOLL_CTL_ADD:
        if (i>=0) return -EEXIST;
        if (ep->n>=MAX_WATCH) return -ENOSPC;
        if (ep->n==ep->cap){
            int nc=ep->cap?ep->cap*2:16; struct epitem *ni=kmalloc(nc*sizeof *ni); if(!ni) return -ENOMEM;
            if (ep->n) memcpy(ni,ep->it,ep->n*sizeof *ni);
            if (ep->it) kfree(ep->it);
            ep->it=ni; ep->cap=nc;
        }
        file_get(tf);
        ep->it[ep->n++]=(struct epitem){ fd,tf,ev.events,ev.data_lo,ev.data_hi,0,0 };
        return 0;
    case EPOLL_CTL_DEL:
        if (i<0) return -ENOENT; ep_drop(ep,i); return 0;
    case EPOLL_CTL_MOD:
        if (i<0) return -ENOENT;
        ep->it[i].events=ev.events; ep->it[i].data_lo=ev.data_lo; ep->it[i].data_hi=ev.data_hi; ep->it[i].disabled=0; ep->it[i].last=0;
        return 0;
    }
    return -EINVAL;
}
/* timeout_ms < 0: forever */
int sys_epoll_wait(int epfd, uint32_t uevents, int max, int timeout_ms, int have_mask, uint32_t umask){
    struct file *ef; struct epoll *ep=ep_of(epfd,&ef); if(!ep) return (epfd>=0&&epfd<NOFILE&&current->g->fds[epfd])?-EINVAL:-EBADF;
    if (max<=0 || max>1024 || !uptr_ok((void*)uevents,max*sizeof(struct epevent))) return max<=0?-EINVAL:-EFAULT;
    uint32_t oldmask=current->sigmask;
    if (have_mask){ if(!uptr_ok((void*)umask,4)) return -EFAULT; current->sigmask=*(uint32_t*)umask&~((1u<<9)|(1u<<19)); }
    struct epevent *out=(struct epevent*)uevents;
    uint32_t deadline = timeout_ms>=0 ? ticks+(uint32_t)(timeout_ms+9)/10 : 0;
    file_get(ef);
    int ret;
    uint32_t fl=irq_save();
    for (;;){
        ret=ep_scan(ep,out,max);
        if (ret || timeout_ms==0) break;
        if (sig_pending(current)){ ret=-EINTR; break; }
        if (timeout_ms>0 && (int32_t)(ticks-deadline)>=0) break;
        current->wchan=&poll_chan; current->wake_tick=timeout_ms>0?deadline:0; current->state=T_SLEEP;
        schedule();
        current->wchan=NULL; current->wake_tick=0;
    }
    irq_restore(fl);
    file_put(ef);
    if (have_mask) current->sigmask=oldmask;
    return ret;
}

/* ---- eventfd ---- */
struct evfd { uint64_t cnt; int sem; };
static int ev_read(struct file *f, void *buf, size_t n){
    struct evfd *e=f->priv; if (n<8) return -EINVAL;
    uint32_t fl=irq_save();
    while (!e->cnt){
        if (f->flags&O_NONBLOCK){ irq_restore(fl); return -EAGAIN; }
        if (sig_pending(current)){ irq_restore(fl); return -EINTR; }
        sleep_on(e);
    }
    uint64_t v; if (e->sem){ v=1; e->cnt--; } else { v=e->cnt; e->cnt=0; }
    irq_restore(fl);
    memcpy(buf,&v,8); wakeup(e);
    return 8;
}
static int ev_write(struct file *f, const void *buf, size_t n){
    struct evfd *e=f->priv; if (n<8) return -EINVAL;
    uint64_t v; memcpy(&v,buf,8); if (v==~0ull) return -EINVAL;
    uint32_t fl=irq_save();
    while (e->cnt > 0xfffffffffffffffeull - v){
        if (f->flags&O_NONBLOCK){ irq_restore(fl); return -EAGAIN; }
        if (sig_pending(current)){ irq_restore(fl); return -EINTR; }
        sleep_on(e);
    }
    e->cnt+=v; irq_restore(fl);
    wakeup(e);
    return 8;
}
static int ev_poll(struct file *f){
    struct evfd *e=f->priv; int m=0;
    if (e->cnt) m|=POLLIN;
    if (e->cnt < 0xfffffffffffffffeull) m|=POLLOUT;
    return m;
}
static void ev_close(struct file *f){ kfree(f->priv); }
static const struct fops ev_ops={ .read=ev_read, .write=ev_write, .poll=ev_poll, .close=ev_close };
int sys_eventfd(uint32_t init, int flags){
    if (flags & ~(1|0x800|0x80000)) return -EINVAL;
    struct evfd *e=kzalloc(sizeof *e); if(!e) return -ENOMEM;
    struct file *f=file_alloc(); if(!f){ kfree(e); return -ENOMEM; }
    e->cnt=init; e->sem=flags&1; f->ops=&ev_ops; f->priv=e; f->flags=O_RDWR|((flags&0x800)?O_NONBLOCK:0);
    int fd=fd_alloc(f); if (fd<0){ file_put(f); return fd; }
    if (flags&0x80000) current->g->cloexec|=1ull<<fd;
    return fd;
}
