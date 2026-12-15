/* Kernel log devices.
 *   /dev/kmsg      the whole kernel log from the oldest message that is still in the ring, as plain text lines ("[ 12.34] ..."),
 *                  ending with EOF at the position the log had when the file was first read - so `more /dev/kmsg`, `cat /dev/kmsg`,
 *                  `grep ... /dev/kmsg` and `less` behave like on a file. With O_NONBLOCK a reader that reached the end gets EAGAIN
 *                  instead of EOF, and new messages keep arriving (follow mode for programs that want it).
 *   /dev/xconsole  live tail of the log, blocks for new messages (xconsole and `tail -f`). */
#include "kernel.h"
static int kl_chan;
struct kl { uint32_t pos, end; int started, follow; };

static struct kl *kst(struct file *f){
    if (!f->priv){ f->priv=kzalloc(sizeof(struct kl)); }
    return f->priv;
}
static int kl_common(struct file *f, void *buf, size_t n, int snapshot){
    if (!uptr_ok(buf,(uint32_t)n)) return -EFAULT;
    struct kl *k=kst(f); if (!k) return -ENOMEM;
    if (!k->started){
        k->started=1;
        if (snapshot){ k->pos=klog_oldest(); k->end=klog_total; }              /* everything we still have, up to now */
        else { uint32_t back=klog_total<2048?klog_total:2048; k->pos=klog_total-back; }
    }
    char tmp[512]; if (n>sizeof tmp) n=sizeof tmp;
    for (;;){
        if (snapshot && !(f->flags&0x800) && k->pos>=k->end) return 0;         /* EOF at the end of the snapshot */
        if (snapshot && (f->flags&0x800)) k->end=klog_total;                    /* follow mode: the end moves */
        int got=klog_tail(&k->pos,tmp,(int)n);
        if (snapshot && !(f->flags&0x800) && k->pos>k->end){ got-=(int)(k->pos-k->end); k->pos=k->end; if (got<0) got=0; }
        if (got>0){ memcpy(buf,tmp,(size_t)got); return got; }
        if (snapshot && !(f->flags&0x800)) return 0;
        if (f->flags&0x800) return -EAGAIN;                                     /* O_NONBLOCK */
        if (sig_pending(current)) return -EINTR;
        current->wake_tick=ticks+10; sleep_on(&kl_chan); current->wake_tick=0;
    }
}
static int km_read(struct file *f, void *b, size_t n){ return kl_common(f,b,n,1); }
static int xc_read(struct file *f, void *b, size_t n){ return kl_common(f,b,n,0); }
static int kl_poll(struct file *f){
    struct kl *k=f->priv;
    if (!k || !k->started) return 1;                                            /* the first read delivers history */
    return (k->pos < klog_total && (k->follow || k->pos < k->end)) ? 1 : 0;
}
static int km_poll(struct file *f){ struct kl *k=f->priv; if (k) k->follow=(f->flags&0x800)!=0; return kl_poll(f); }
static void kl_close(struct file *f){ if (f->priv){ kfree(f->priv); f->priv=NULL; } }
static const struct fops km_ops={km_read,NULL,NULL,km_poll,kl_close};
static const struct fops xc_ops={xc_read,NULL,NULL,kl_poll,kl_close};
void klogdev_init(void){ vfs_mkdev("/dev/xconsole",&xc_ops,NULL); vfs_mkdev("/dev/kmsg",&km_ops,NULL); }
