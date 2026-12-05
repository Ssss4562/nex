/* socketcall(2) multiplexer: AF_UNIX stream here, AF_INET handled by net.c */
#include "kernel.h"

int net_bind(struct file *f, uint32_t addr, int len);
int net_connect(struct file *f, uint32_t addr, int len);
int net_listen(struct file *f, int backlog);
int net_accept(struct file *f, struct file **out, uint32_t addr, uint32_t lenp);
int net_sendto(struct file *f, const void *buf, int len, uint32_t addr, int alen);
int net_recvfrom(struct file *f, void *buf, int len, uint32_t addr, uint32_t lenp);
int net_name(struct file *f, int peer, uint32_t addr, uint32_t lenp);
int net_sockopt(struct file *f, int set, int level, int opt, uint32_t val, uint32_t lenp);
int net_is_net(struct file *f);
int net_shutdown(struct file *f, int how);

static struct file *getf(int fd){ return (fd>=0 && fd<NOFILE) ? current->g->fds[fd] : NULL; }
static int ustr(const char *s){ for(int i=0;i<108;i++){ if(!uptr_ok(s+i,1)) return 0; if(!s[i]) return 1; } return 0; }
static int upath(uint32_t addr, int len, char *out){
    if (len<3 || !uptr_ok((void*)addr,len)) return -EFAULT;
    if (*(uint16_t*)addr!=1) return -EAFNOSUPPORT;
    int n=len-2; if(n>107) n=107; memcpy(out,(char*)addr+2,n); out[n]=0; return 0;
}
static int install(struct file *f, int flags){
    if (flags&O_NONBLOCK) f->flags|=O_NONBLOCK;
    int fd=fd_alloc(f); if(fd<0){ file_put(f); return fd; }
    if (flags&0x80000) current->g->cloexec|=1ull<<fd;
    return fd;
}

int net_socketcall_k(int call, uint32_t *args);
int net_socketcall(int call, uint32_t *uargs){
    uint32_t k[6]; if (!uptr_ok(uargs,24)) return -EFAULT; memcpy(k,uargs,24);
    return net_socketcall_k(call,k);
}
int net_socketcall_k(int call, uint32_t *args){
    uint32_t a0=args[0],a1=args[1],a2=args[2],a3=args[3],a4=args[4],a5=args[5];
    struct file *f;
    switch (call){
    case 1: { struct file *nf; int r=sock_socket((int)a0,(int)a1,(int)a2,&nf); if(r) return r; return install(nf,a1&0x800|a1&0x80000); }
    case 8: { struct file *x,*y; if(!uptr_ok((void*)a3,8)) return -EFAULT; int r=sock_pair(&x,&y); if(r) return r;
        int f1=install(x,a1&0x800|a1&0x80000); if(f1<0){ file_put(y); return f1; }
        int f2=install(y,a1&0x800|a1&0x80000); if(f2<0){ return f2; }
        ((int*)a3)[0]=f1; ((int*)a3)[1]=f2; return 0; }
    }
    f=getf((int)a0); if(!f) return -EBADF;
    int isnet=net_is_net(f), isun=sock_is_unix(f);
    if (!isnet && !isun) return -ENOTSOCK;
    switch (call){
    case 2: if (isnet) return net_bind(f,a1,(int)a2); { char p[108]; int r=upath(a1,(int)a2,p); if(r) return r; return sock_bind(f,p); }
    case 3: if (isnet) return net_connect(f,a1,(int)a2); { char p[108]; int r=upath(a1,(int)a2,p); if(r) return r; return sock_connect(f,p); }
    case 4: if (isnet) return net_listen(f,(int)a1); return sock_listen(f);
    case 5: case 18: { struct file *nf; int r= isnet ? net_accept(f,&nf,a1,a2) : sock_accept(f,&nf); if(r) return r;
        if (!isnet && a1 && a2 && uptr_ok((void*)a2,4) && *(uint32_t*)a2>=2 && uptr_ok((void*)a1,2)){ *(uint16_t*)a1=1; *(uint32_t*)a2=2; }
        return install(nf, call==18 ? (int)(a3&(0x800|0x80000)) : 0); }
    case 6: case 7: if (isnet) return net_name(f,call==7,a1,a2);
        if (a1 && a2 && uptr_ok((void*)a2,4) && *(uint32_t*)a2>=2 && uptr_ok((void*)a1,2)){ *(uint16_t*)a1=1; *(uint32_t*)a2=2; } return 0;
    case 9: case 11: if (a2 && !uptr_ok((void*)a1,a2)) return -EFAULT;
        if (isnet) return net_sendto(f,(void*)a1,(int)a2,call==11?a4:0,(int)a5);
        return file_write(f,(void*)a1,a2);
    case 10: case 12: if (a2 && !uptr_ok((void*)a1,a2)) return -EFAULT;
        if (isnet) return net_recvfrom(f,(void*)a1,(int)a2,call==12?a4:0,call==12?a5:0);
        if ((a3&0x40) && !(f->flags&O_NONBLOCK)){ int sv=f->flags; f->flags|=O_NONBLOCK; int r=file_read(f,(void*)a1,a2); f->flags=sv; return r; }
        return file_read(f,(void*)a1,a2);
    case 13: if (isnet) return net_shutdown(f,(int)a1); return 0;
    case 14: if (isnet) return net_sockopt(f,1,(int)a1,(int)a2,a3,a4); return 0;
    case 15: if (isnet) return net_sockopt(f,0,(int)a1,(int)a2,a3,a4);
        if (a3 && a4 && uptr_ok((void*)a3,4) && uptr_ok((void*)a4,4)){ *(int*)a3=0; *(uint32_t*)a4=4; } return 0;
    case 16: case 17: { /* sendmsg / recvmsg: name, namelen, iov, iovlen, control, controllen, flags */
        if (!uptr_ok((void*)a1,28)) return -EFAULT; uint32_t *m=(uint32_t*)a1; uint32_t *iov=(uint32_t*)m[2]; int cnt=(int)m[3];
        if (cnt<0||cnt>64||!uptr_ok(iov,cnt*8)) return -EFAULT;
        int total=0;
        for (int i=0;i<cnt;i++){
            if (!iov[2*i+1]) continue; if(!uptr_ok((void*)iov[2*i],iov[2*i+1])) return -EFAULT;
            int r;
            if (call==16) r= isnet ? net_sendto(f,(void*)iov[2*i],(int)iov[2*i+1],m[0],(int)m[1]) : file_write(f,(void*)iov[2*i],iov[2*i+1]);
            else r= isnet ? net_recvfrom(f,(void*)iov[2*i],(int)iov[2*i+1],i==0?m[0]:0,i==0?(uint32_t)&m[1]:0) : file_read(f,(void*)iov[2*i],iov[2*i+1]);   /* fill msg_name/msg_namelen: musl's resolver checks the reply's source address */
            if (r<0) return total?total:r; total+=r; if ((uint32_t)r<iov[2*i+1]) break;
        }
        if (call==17){ m[5]=0; m[6]=0; } return total; }
    }
    return -EINVAL;
}
