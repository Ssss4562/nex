/* /dev/xconsole (and /dev/kmsg): a live tail of the kernel log, for xconsole and friends.
 * xconsole on Linux reads /dev/xconsole (normally a FIFO fed by syslogd); here the kernel log feeds it directly. */
#include "kernel.h"
static int kl_chan;
static uint32_t *kpos(struct file *f){ return (uint32_t*)&f->priv; }          /* the pointer slot holds our read position; flag below tells if set */
static int kl_read(struct file *f, void *buf, size_t n){
    if (!uptr_ok(buf,(uint32_t)n)) return -EFAULT;
    if (!(f->flags & 0x40000000)){ uint32_t back = klog_total<2048 ? klog_total : 2048; *kpos(f)=klog_total-back; f->flags|=0x40000000; }   /* start with some recent history */
    char tmp[256]; if (n>sizeof tmp) n=sizeof tmp;
    for (;;){
        int got=klog_tail(kpos(f),tmp,(int)n);
        if (got>0){ memcpy(buf,tmp,(size_t)got); return got; }
        if (f->flags&0x800) return -EAGAIN;                                     /* O_NONBLOCK */
        current->wake_tick=ticks+10; sleep_on(&kl_chan); current->wake_tick=0;
    }
}
static int kl_poll(struct file *f){
    if (!(f->flags & 0x40000000)) return 1;                                     /* first read will deliver history */
    return (*kpos(f) < klog_total) ? 1 : 0;
}
static const struct fops kl_ops={kl_read,NULL,NULL,kl_poll,NULL};
void klogdev_init(void){ vfs_mkdev("/dev/xconsole",&kl_ops,NULL); vfs_mkdev("/dev/kmsg",&kl_ops,NULL); }
