#include "kernel.h"

extern int poll_chan;

/* ---- byte queue shared by pipes and sockets ---- */
struct bq { uint8_t *buf; uint32_t cap, rd, cnt; int readers, writers; };
#define PIPE_CAP 4096
#define SOCK_CAP 262144
static struct bq *bq_init(struct bq *q, uint32_t cap){
    q->buf=kzalloc(cap); if(!q->buf) return NULL;
    q->cap=cap; q->rd=q->cnt=0; return q;
}
static void bq_free(struct bq *q){ if(q->buf) kfree(q->buf); q->buf=NULL; }

static int bq_read(struct bq *q, void *b, size_t n, int nonblock){
    uint32_t fl=irq_save();
    while (q->cnt==0){
        if (q->writers==0){ irq_restore(fl); return 0; }
        if (nonblock){ irq_restore(fl); return -11; }
        if (current->killed){ irq_restore(fl); return -EINTR; }
        sleep_on(q);
    }
    uint8_t *o=b; size_t k=0;
    while (k<n && q->cnt){ o[k++]=q->buf[q->rd]; q->rd=(q->rd+1)%q->cap; q->cnt--; }
    irq_restore(fl); wakeup(q); return (int)k;
}
static int bq_write(struct bq *q, const void *b, size_t n, int nonblock){
    const uint8_t *s=b; size_t k=0;
    while (k<n){
        uint32_t fl=irq_save();
        while (q->cnt==q->cap){
            if (q->readers==0){ irq_restore(fl); return -EPIPE; }
            /* A non-blocking write that already moved bytes keeps waiting: X clients and the
               X server both abort the connection when one reply goes out in pieces. Only a
               write that cannot start at all reports EAGAIN. */
            if (nonblock && k==0){ irq_restore(fl); return -11; }
            if (current->killed){ irq_restore(fl); return -EINTR; }
            sleep_on(q);
        }
        if (q->readers==0){ irq_restore(fl); return -EPIPE; }
        while (k<n && q->cnt<q->cap){ q->buf[(q->rd+q->cnt)%q->cap]=s[k++]; q->cnt++; }
        irq_restore(fl); wakeup(q);
    }
    return (int)n;
}

/* ---- pipes ---- */
static int pipe_read(struct file *f, void *b, size_t n){ return bq_read(f->priv,b,n,f->flags&O_NONBLOCK); }
static int pipe_write(struct file *f, const void *b, size_t n){ return bq_write(f->priv,b,n,f->flags&O_NONBLOCK); }
static int pipe_poll(struct file *f){
    struct bq *q=f->priv; int m=0;
    if ((f->flags&3)==O_RDONLY){ if(q->cnt) m|=POLLIN; if(!q->writers) m|=POLLHUP|POLLIN; }
    else { if(q->cnt<q->cap) m|=POLLOUT; if(!q->readers) m|=POLLHUP; }
    return m;
}
static void pipe_close(struct file *f){
    struct bq *q=f->priv;
    if ((f->flags&3)==O_RDONLY) q->readers--; else q->writers--;
    wakeup(q);
    if (!q->readers && !q->writers){ bq_free(q); kfree(q); }
}
static const struct fops pipe_ops={pipe_read,pipe_write,NULL,pipe_poll,pipe_close};
int pipe_create(struct file **r, struct file **w){
    struct bq *q=kzalloc(sizeof *q); if(!q) return -ENOMEM;
    if(!bq_init(q,PIPE_CAP)){ kfree(q); return -ENOMEM; }
    q->readers=q->writers=1;
    *r=file_alloc(); *w=file_alloc();
    if(!*r||!*w) return -ENOMEM;
    (*r)->ops=(*w)->ops=&pipe_ops; (*r)->priv=(*w)->priv=q;
    (*r)->flags=O_RDONLY; (*w)->flags=O_WRONLY;
    return 0;
}

/* ---- AF_UNIX stream sockets ---- */
struct conn { struct bq q[2]; int refs; };          /* q[0]: client->server, q[1]: server->client */
struct sock {
    int state; /* 0 new, 1 bound, 2 listen, 3 connected */
    struct inode *ino; struct sock *pending[8]; int npend;
    struct conn *c; int side;                          /* side 0 = client */
};
static struct bq *rxq(struct sock *s){ return &s->c->q[s->side?0:1]; }
static struct bq *txq(struct sock *s){ return &s->c->q[s->side?1:0]; }

static int sock_read(struct file *f, void *b, size_t n){
    struct sock *s=f->priv; if(s->state!=3) return -EINVAL;
    return bq_read(rxq(s),b,n,f->flags&O_NONBLOCK);
}
static int sock_write(struct file *f, const void *b, size_t n){
    struct sock *s=f->priv; if(s->state!=3) return -EINVAL;
    return bq_write(txq(s),b,n,f->flags&O_NONBLOCK);
}
static int sock_poll(struct file *f){
    struct sock *s=f->priv; int m=0;
    if (s->state==2) return s->npend?POLLIN:0;
    if (s->state!=3) return 0;
    struct bq *r=rxq(s), *t=txq(s);
    if (r->cnt) m|=POLLIN;
    if (!r->writers){ m|=POLLIN|POLLHUP; }
    if (t->cnt<t->cap) m|=POLLOUT;
    return m;
}
static void sock_close(struct file *f){
    struct sock *s=f->priv;
    if (s->state==3){
        rxq(s)->readers--; txq(s)->writers--;
        wakeup(rxq(s)); wakeup(txq(s)); wakeup(&poll_chan);
        if (--s->c->refs==0){ bq_free(&s->c->q[0]); bq_free(&s->c->q[1]); kfree(s->c); }
    }
    if (s->state==2 && s->ino){ s->ino->priv=NULL; }
    kfree(s);
}
static int sock_ioctl(struct file *f, uint32_t c, uint32_t a){
    if (c==0x5421){ int v=a; if (a>=USER_BASE && uptr_ok((void*)a,4)) v=*(int*)a; if(v) f->flags|=O_NONBLOCK; else f->flags&=~O_NONBLOCK; return 0; }
    if (c==0x541B){ struct sock *s=f->priv; int n=0; if (s->state==3) n=rxq(s)->cnt; if(uptr_ok((void*)a,4)) *(int*)a=n; return 0; }
    return -ENOTTY;
}
static const struct fops sock_ops={sock_read,sock_write,sock_ioctl,sock_poll,sock_close};

int net_socket(int dom, int type, int proto, struct file **out);
int sock_socket(int dom, int type, int proto, struct file **out){
    if (dom==2||dom==16||dom==17) return net_socket(dom,type,proto,out);          /* AF_INET, AF_NETLINK, AF_PACKET */
    if (dom==1 && (type&0xF)==2) return net_socket(2,type,0,out);   /* AF_UNIX datagram: only used by libc for interface ioctls (if_nametoindex); backed by a UDP socket */
    if (dom!=1 || (type&0xF)!=1) return -EAFNOSUPPORT;
    struct sock *s=kzalloc(sizeof *s); struct file *f=file_alloc();
    if(!s||!f) return -ENOMEM;
    f->ops=&sock_ops; f->priv=s; f->flags=O_RDWR; *out=f; return 0;
}
int sock_pair(struct file **a, struct file **b){
    struct conn *c=kzalloc(sizeof *c); if(!c) return -ENOMEM; c->refs=2;
    if(!bq_init(&c->q[0],SOCK_CAP)||!bq_init(&c->q[1],SOCK_CAP)){ kfree(c); return -ENOMEM; }
    for (int i=0;i<2;i++){ c->q[i].readers=1; c->q[i].writers=1; }
    struct sock *s0=kzalloc(sizeof *s0), *s1=kzalloc(sizeof *s1);
    s0->state=3; s0->c=c; s0->side=0; s1->state=3; s1->c=c; s1->side=1;
    *a=file_alloc(); *b=file_alloc(); if(!*a||!*b) return -ENOMEM;
    (*a)->ops=(*b)->ops=&sock_ops; (*a)->priv=s0; (*b)->priv=s1; (*a)->flags=(*b)->flags=O_RDWR; return 0;
}
int sock_is_unix(struct file *f){ return f->ops==&sock_ops; }
int sock_bind(struct file *f, const char *path){
    struct sock *s=f->priv; if (f->ops!=&sock_ops||s->state) return -EINVAL;
    struct inode *n=vfs_create(path,current->g->cwd,T_SOCK,0777); if(!n) return -EEXIST;
    n->priv=s; s->ino=n; s->state=1; return 0;
}
int sock_listen(struct file *f){
    struct sock *s=f->priv; if (f->ops!=&sock_ops||s->state!=1) return -EINVAL;
    s->state=2; return 0;
}
static struct sock *mk_end(struct conn *c,int side){
    struct sock *s=kzalloc(sizeof *s); s->state=3; s->c=c; s->side=side; return s;
}
int sock_connect(struct file *f, const char *path){
    struct sock *s=f->priv; if (f->ops!=&sock_ops||s->state) return -EINVAL;
    struct inode *n=vfs_lookup(path,current->g->cwd);
    if (!n||n->type!=T_SOCK||!n->priv) return -ECONNREFUSED;
    struct sock *l=n->priv; if (l->state!=2||l->npend>=8) return -ECONNREFUSED;
    struct conn *c=kzalloc(sizeof *c); if(!c) return -ENOMEM;
    if(!bq_init(&c->q[0],SOCK_CAP)||!bq_init(&c->q[1],SOCK_CAP)){ kfree(c); return -ECONNREFUSED; }
    c->refs=2;
    for (int i=0;i<2;i++){ c->q[i].readers=1; c->q[i].writers=1; }
    s->state=3; s->c=c; s->side=0;
    l->pending[l->npend++]=mk_end(c,1);
    wakeup(l); wakeup(&poll_chan);
    return 0;
}
int sock_accept(struct file *f, struct file **out){
    struct sock *l=f->priv; if (f->ops!=&sock_ops||l->state!=2) return -EINVAL;
    uint32_t fl=irq_save();
    while (!l->npend){
        if (current->killed){ irq_restore(fl); return -EINTR; }
        sleep_on(l);
    }
    struct sock *e=l->pending[0];
    for (int i=1;i<l->npend;i++) l->pending[i-1]=l->pending[i];
    l->npend--; irq_restore(fl);
    struct file *nf=file_alloc(); if(!nf) return -ENOMEM;
    nf->ops=&sock_ops; nf->priv=e; nf->flags=O_RDWR; *out=nf; return 0;
}
