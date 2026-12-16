/* Linux i386 ABI compatibility layer (subset sufficient for musl-static programs) */
#include "kernel.h"

void sleep_ticks(uint32_t n);
int sys_sigreturn_old(struct regs *r);
int do_mount(const char *src, const char *tgt, const char *type);
int net_socketcall(int call, uint32_t *args);
int net_socketcall_k(int call, uint32_t *args);
uint32_t boot_time;
static char hostname_buf[65]="nex";
/* per-call log of unimplemented syscalls; flip to 1 when porting a new program */
int sys_trace=0;
extern int sys_trace;

int uptr_ok(const void *p, uint32_t len){
    uint32_t a=(uint32_t)p;
    if (a<USER_BASE || a+len<a || a+len>USER_TOP) return 0;
    if (!current || current->pd==kernel_pd) return 0;
    for (uint32_t x=a&~0xFFFu; x<a+len; x+=PAGE_SIZE) if (!vmm_phys(current->pd,x)) return 0;
    return 1;
}
static int ustr_ok(const char *s){
    uint32_t a=(uint32_t)s;
    for (int i=0;i<4096;i++){
        if (((a+i)&0xFFF)==0 || i==0){ if (!uptr_ok((void*)(a+i),1)) return 0; }
        if (!s[i]) return 1;
    }
    return 0;
}
static struct file *getf(int fd){ return (fd>=0 && fd<NOFILE) ? current->g->fds[fd] : NULL; }

struct pollfd { int fd; short events, revents; };
static int do_poll(struct pollfd *fds, int n, int timeout){
    uint32_t deadline = timeout>=0 ? ticks+(uint32_t)(timeout+9)/10 : 0;
    uint32_t fl=irq_save();
    for (;;){
        int ready=0;
        for (int i=0;i<n;i++){
            struct file *f=getf(fds[i].fd); fds[i].revents=0;
            if (fds[i].fd<0) continue;
            if (!f){ fds[i].revents=0x20; ready++; continue; }
            int m=file_poll(f) & (fds[i].events|POLLHUP);
            if (m){ fds[i].revents=m; ready++; }
        }
        if (ready || timeout==0){ irq_restore(fl); return ready; }
        if (sig_pending(current)){ irq_restore(fl); return -EINTR; }
        if (timeout>=0 && (int32_t)(ticks-deadline)>=0){ irq_restore(fl); return 0; }
        current->wchan=&poll_chan; current->wake_tick=deadline; current->state=T_SLEEP;
        schedule();
        current->wchan=NULL; current->wake_tick=0;
    }
}

/* ---- helpers ---- */
static struct inode *at_base(int dirfd, const char *path){
    if (path[0]=='/' || dirfd==-100) return current->g->cwd;
    struct file *f=getf(dirfd); if (!f||!f->ino||f->ino->type!=T_DIR) return NULL;
    return f->ino;
}
static int open_common(int dirfd, uint32_t upath, int flags, int mode){
    if (!ustr_ok((char*)upath)) return -EFAULT;
    struct inode *base=at_base(dirfd,(char*)upath); if (!base) return -EBADF;
    struct file *f; int r=vfs_open_at(base,(char*)upath,flags,mode,&f); if (r) return r;
    int fd=fd_alloc(f); if (fd<0){ file_put(f); return fd; }
    if (flags&0x80000) current->g->cloexec|=1ull<<fd;
    return fd;
}
static int stat_common(int dirfd, uint32_t upath, uint32_t ubuf, int nofollow){
    if (!uptr_ok((void*)ubuf,96)) return -EFAULT;
    if (!ustr_ok((char*)upath)) return -EFAULT;
    struct inode *base=at_base(dirfd,(char*)upath); if (!base) return -EBADF;
    struct inode *n= nofollow ? vfs_lookup_nofollow((char*)upath,base) : vfs_lookup((char*)upath,base);
    if (!n) return -ENOENT;
    vfs_fill_stat64(n,(uint8_t*)ubuf); return 0;
}
static int fstat_common(int fd, uint32_t ubuf){
    struct file *f=getf(fd); if(!f) return -EBADF;
    if (!uptr_ok((void*)ubuf,96)) return -EFAULT;
    if (f->ino){ vfs_fill_stat64(f->ino,(uint8_t*)ubuf); return 0; }
    memset((void*)ubuf,0,96);
    *(uint32_t*)(ubuf+16)=(sock_is_unix(f)?S_IFSOCK:S_IFIFO)|0600; *(uint32_t*)(ubuf+20)=1; *(uint32_t*)(ubuf+52)=4096;
    return 0;
}
static uint32_t mode_ok(struct inode *n, int m){ return m?(uint32_t)vfs_access_real(n,m&7):0; }   /* access(2): real uid/gid */
static int do_unmap(uint32_t va, uint32_t len){
    uint32_t s=va&~0xFFFu, e=(va+len+0xFFF)&~0xFFFu;
    for (uint32_t a=s;a<e;a+=PAGE_SIZE){
        uint32_t di=a>>22; if (!(current->pd[di]&PTE_P)) continue;
        uint32_t *pt=(uint32_t*)(current->pd[di]&~0xFFF); uint32_t *pe=&pt[(a>>12)&0x3FF];
        if (*pe&PTE_P){ if (!(*pe&PTE_NOFREE)) pmm_free(*pe&~0xFFF); *pe=0; asm volatile("invlpg (%0)"::"r"(a):"memory"); }
    }
    return 0;
}
int net_ring_map(struct file *f, uint32_t va, uint32_t len); int net_is_net(struct file *f);
static int32_t do_mmap(uint32_t addr, uint32_t len, int prot, int flags, int fd, uint32_t off){
    (void)prot;
    len=(len+0xFFF)&~0xFFFu; if (!len) return -EINVAL;
    struct file *f=NULL;
    if (!(flags&0x20)){ f=getf(fd); if(!f) return -EBADF; }
    uint32_t va;
    if (flags&0x10){
        va=addr; if ((va&0xFFF)||va<USER_BASE||va+len>USER_TOP) return -EINVAL;
        do_unmap(va,len);
    } else {
        va=current->g->mmap_top; if (va+len>USER_FB_BASE) return -ENOMEM;
        current->g->mmap_top=va+len;
    }
    if (f && f->ino && f->ino->type==T_DEV && !strcmp(f->ino->name,"fb0")){
        uint32_t fbmax=gpu_present()?gpu_vram():fbi.pitch*fbi.height;
        for (uint32_t o=0;o<len && o<fbmax;o+=PAGE_SIZE) vmm_map(current->pd,va+o,fbi.phys+o,PTE_W|PTE_U|PTE_NOFREE|fb_pte_flags);
        return (int32_t)va;
    }
    if (f && !f->ino && net_is_net(f)){                         /* packet socket ring */
        int r=net_ring_map(f,va,len); if (r) return r; return (int32_t)va; }
    if (vmm_alloc_range(current->pd,va,len)) return -ENOMEM;
    if (f && f->ino && f->ino->type==T_REG){
        uint32_t o=off*4096u;
        if (o<f->ino->size){ uint32_t n=f->ino->size-o; if (n>len) n=len; memcpy((void*)va,f->ino->data+o,n); }
    }
    return (int32_t)va;
}
static int32_t do_mremap(uint32_t old, uint32_t oldlen, uint32_t newlen, int flags){
    oldlen=(oldlen+0xFFF)&~0xFFFu; newlen=(newlen+0xFFF)&~0xFFFu;
    if (newlen<=oldlen){ if (newlen<oldlen) do_unmap(old+newlen,oldlen-newlen); return (int32_t)old; }
    if (old+oldlen==current->g->mmap_top && old+newlen<=USER_FB_BASE){
        if (vmm_alloc_range(current->pd,old+oldlen,newlen-oldlen)) return -ENOMEM;
        current->g->mmap_top=old+newlen; return (int32_t)old;
    }
    if (!(flags&1)) return -ENOMEM;
    int32_t nv=do_mmap(0,newlen,3,0x22,-1,0); if (nv<0 && nv>-4096) return nv;
    memcpy((void*)nv,(void*)old,oldlen); do_unmap(old,oldlen); return nv;
}
static int rw_iov(int fd, uint32_t iov, int cnt, int wr){
    struct file *f=getf(fd); if(!f) return -EBADF;
    if (cnt<0||cnt>1024||!uptr_ok((void*)iov,cnt*8)) return -EFAULT;
    int total=0; uint32_t *v=(uint32_t*)iov;
    for (int i=0;i<cnt;i++){
        if (!v[2*i+1]) continue;
        if (!uptr_ok((void*)v[2*i],v[2*i+1])) return total?total:-EFAULT;
        int r= wr ? file_write(f,(void*)v[2*i],v[2*i+1]) : file_read(f,(void*)v[2*i],v[2*i+1]);
        if (r<0) return total?total:r;
        total+=r; if ((uint32_t)r<v[2*i+1]) break;
    }
    return total;
}
static int pdiff(uint32_t sec, uint32_t nsec){ return (int)(sec*1000+nsec/1000000); }
static void put_clock(int clk, uint32_t *sec, uint32_t *nsec){
    if (clk==0){ *sec=unix_now(); *nsec=(ticks%100)*10000000u; }
    else { *sec=ticks/100; *nsec=(ticks%100)*10000000u; }
}
static int do_select(int n, uint32_t rd, uint32_t wr, uint32_t ex, int timeout_ms){
    if (n<0||n>NOFILE) return -EINVAL;
    uint32_t words=(n+31)/32; struct pollfd pf[NOFILE]; int np=0; int map[NOFILE];
    for (int fd=0;fd<n;fd++){
        int ev=0;
        if (rd && (((uint32_t*)rd)[fd/32]>>(fd%32))&1) ev|=POLLIN;
        if (wr && (((uint32_t*)wr)[fd/32]>>(fd%32))&1) ev|=POLLOUT;
        if (ev){ pf[np].fd=fd; pf[np].events=ev; map[np]=fd; np++; }
    }
    int r=do_poll(pf,np,timeout_ms); if (r<0) return r;
    if (rd) memset((void*)rd,0,words*4); if (wr) memset((void*)wr,0,words*4); if (ex) memset((void*)ex,0,words*4);
    int cnt=0;
    for (int i=0;i<np;i++){
        int fd=map[i];
        if ((pf[i].revents&(POLLIN|POLLHUP)) && (pf[i].events&POLLIN) && rd){ ((uint32_t*)rd)[fd/32]|=1u<<(fd%32); cnt++; }
        if ((pf[i].revents&POLLOUT) && (pf[i].events&POLLOUT) && wr){ ((uint32_t*)wr)[fd/32]|=1u<<(fd%32); cnt++; }
    }
    return cnt;
}

struct psinfo { int pid, ppid, state; uint32_t ticks; char name[16]; };
struct meminfo { uint32_t total_pages, free_pages, heap_used, heap_size, ticks, ntasks; };

void syscall_dispatch(struct regs *r){
    uint32_t n=r->eax, a=r->ebx, b=r->ecx, c=r->edx, d=r->esi, e=r->edi;
    int ret=-ENOSYS;
    asm volatile("sti");
    switch (n){
    case 1: do_thread_exit((int)a);
    case 252: do_exit((int)a);
    case 2: ret=do_fork(r); break;
    case 120: { /* clone: musl fork/posix_spawn use flags SIGCHLD [|CLONE_VM|CLONE_VFORK] */
        ret=do_clone(r,a,b,c,d,e); break; }
    case 190: ret=do_fork(r); break;     /* vfork -> fork */
    case 3: { struct file *f=getf(a); if(!f){ret=-EBADF;break;} if(!uptr_ok((void*)b,c)){ret=-EFAULT;break;} ret=file_read(f,(void*)b,c); break; }
    case 4: { struct file *f=getf(a); if(!f){ret=-EBADF;break;} if(!uptr_ok((void*)b,c)){ret=-EFAULT;break;} ret=file_write(f,(void*)b,c); break; }
    case 5: ret=open_common(-100,a,(int)b,(int)c); break;
    case 8: ret=open_common(-100,a,O_WRONLY|O_CREAT|O_TRUNC,(int)b); break;
    case 295: ret=open_common((int)a,b,(int)c,(int)d); break;
    case 6: { struct file *f=getf(a); if(!f){ret=-EBADF;break;} current->g->fds[a]=NULL; current->g->cloexec&=~(1ull<<a); file_put(f); ret=0; break; }
    case 7: case 114: { if(b && !uptr_ok((void*)b,4)){ret=-EFAULT;break;} ret=do_waitpid((int)a,(int*)b,(int)c); break; }
    case 10: if(!ustr_ok((char*)a)){ret=-EFAULT;break;} ret=vfs_unlink((char*)a); break;
    case 40: { if(!ustr_ok((char*)a)){ret=-EFAULT;break;} struct inode *i=vfs_lookup_nofollow((char*)a,current->g->cwd);
        ret=!i?-ENOENT: i->type!=T_DIR?-ENOTDIR : vfs_unlink((char*)a); break; }
    case 301: { if(!ustr_ok((char*)b)){ret=-EFAULT;break;} struct inode *base=at_base((int)a,(char*)b); if(!base){ret=-EBADF;break;}
        struct inode *sv=current->g->cwd; current->g->cwd=base;
        if (c&0x200){ struct inode *i=vfs_lookup_nofollow((char*)b,base); ret=!i?-ENOENT: i->type!=T_DIR?-ENOTDIR : vfs_unlink((char*)b); }
        else { struct inode *i=vfs_lookup_nofollow((char*)b,base); ret=(i&&i->type==T_DIR)?-EISDIR:vfs_unlink((char*)b); }
        current->g->cwd=sv; break; }
    case 11: {
        if(!ustr_ok((char*)a)){ret=-EFAULT;break;}
        if(b && !uptr_ok((void*)b,4)){ret=-EFAULT;break;}
        if(c && !uptr_ok((void*)c,4)){ret=-EFAULT;break;}
        ret=do_execve((char*)a,(char**)b,(char**)c,r); if(ret==0) return; break; }
    case 12: { if(!ustr_ok((char*)a)){ret=-EFAULT;break;}
        struct inode *i=vfs_lookup((char*)a,current->g->cwd);
        if(!i) ret=-ENOENT; else if(i->type!=T_DIR) ret=-ENOTDIR; else if (vfs_access(i,1)) ret=-EACCES; else { current->g->cwd=i; ret=0; } break; }
    case 133: { struct file *f=getf(a); if(!f||!f->ino||f->ino->type!=T_DIR){ret=-EBADF;break;} current->g->cwd=f->ino; ret=0; break; }
    case 13: ret=(int)unix_now(); break;
    case 15: { if(!ustr_ok((char*)a)){ret=-EFAULT;break;} struct inode *i=vfs_lookup((char*)a,current->g->cwd); if(!i){ret=-ENOENT;break;} ret=vfs_chmod(i,b); break; }
    case 94: { struct file *f=getf(a); if(!f||!f->ino){ret=-EBADF;break;} ret=vfs_chmod(f->ino,b); break; }
    case 306: { if(!ustr_ok((char*)b)){ret=-EFAULT;break;} struct inode *bs=at_base((int)a,(char*)b); struct inode *i=bs?vfs_lookup((char*)b,bs):NULL; if(!i){ret=-ENOENT;break;} ret=vfs_chmod(i,c); break; }
    case 16: case 182: case 198: case 212: {                      /* chown / lchown (16/182 and the 32-bit-id variants 198/212) */
        if(!ustr_ok((char*)a)){ret=-EFAULT;break;}
        struct inode *i=(n==16||n==198)?vfs_lookup_nofollow((char*)a,current->g->cwd):vfs_lookup((char*)a,current->g->cwd);
        if (n==16||n==182){ b=(b==0xFFFF)?0xFFFFFFFFu:b; c=(c==0xFFFF)?0xFFFFFFFFu:c; }
        ret=!i?-ENOENT:vfs_chown(i,b,c); break; }
    case 95: case 207: { struct file *f=getf(a); if(!f||!f->ino){ret=-EBADF;break;} ret=vfs_chown(f->ino,b,c); break; }
    case 298: { if(!ustr_ok((char*)b)){ret=-EFAULT;break;} struct inode *bs=at_base((int)a,(char*)b); if(!bs){ret=-EBADF;break;}
        struct inode *i=(e&0x100)?vfs_lookup_nofollow((char*)b,bs):vfs_lookup((char*)b,bs); ret=!i?-ENOENT:vfs_chown(i,c,d); break; }   /* fchownat */
    case 19: { struct file *f=getf(a); if(!f){ret=-EBADF;break;} if(!f->ino||f->ino->type==T_DEV){ret=-ESPIPE;break;}
        if(f->ino->type!=T_REG && f->ino->type!=T_DIR){ret=-ESPIPE;break;}
        int32_t off=(int32_t)b, np= c==0?off : c==1?(int32_t)f->pos+off : (int32_t)f->ino->size+off;
        if (np<0){ret=-EINVAL;break;} f->pos=np; ret=np; break; }
    case 140: { struct file *f=getf(a); if(!f||!uptr_ok((void*)d,8)){ret=f?-EFAULT:-EBADF;break;}
        if(!f->ino||(f->ino->type!=T_REG&&f->ino->type!=T_DIR)){ret=-ESPIPE;break;}
        int32_t off=(int32_t)c, np= e==0?off : e==1?(int32_t)f->pos+off : (int32_t)f->ino->size+off;
        if (np<0){ret=-EINVAL;break;} f->pos=np; ((uint32_t*)d)[0]=np; ((uint32_t*)d)[1]=0; ret=0; break; }
    case 20: ret=current->tgid; break;
    case 224: ret=current->pid; break;
    case 64: ret=current->ppid; break;
    case 323: ret=sys_eventfd(a,0); break;
    case 328: ret=sys_eventfd(a,(int)b); break;
    case 254: ret=sys_epoll_create(0); break;
    case 329: ret=sys_epoll_create((int)a); break;
    case 255: ret=sys_epoll_ctl((int)a,(int)b,(int)c,d); break;
    case 256: ret=sys_epoll_wait((int)a,b,(int)c,(int)d,0,0); break;
    case 319: ret=sys_epoll_wait((int)a,b,(int)c,(int)d,e!=0,e); break;
    case 441: { /* epoll_pwait2: timeout is a 64-bit timespec (NULL = forever) */
        int ms=-1;
        if (d){ if(!uptr_ok((void*)d,16)){ret=-EFAULT;break;} uint32_t *w=(uint32_t*)d; uint32_t sec=w[0], ns=w[2];
            ms = (w[1]||(int32_t)sec<0 || sec>2000000) ? 2000000000 : (int)(sec*1000+(ns+999999)/1000000); }
        ret=sys_epoll_wait((int)a,b,(int)c,ms,e!=0,e); break; }
    case 24: case 47: case 49: case 50: case 199: case 200: case 201: case 202:
    case 23: case 46: case 70: case 71: case 164: case 165: case 170: case 171: case 80: case 81:
    case 208: case 209: case 210: case 211: case 213: case 214: case 215: case 216: case 138: case 139: case 203: case 204: case 205: case 206:
        ret=cred_sys(n,a,b,c); break;
    case 75: ret=0; break;   /* setres[ug]id32 / set[ug]id32 / setfs[ug]id / setrlimit: single-user system, accept */
    case 191: { /* ugetrlimit(resource, struct rlimit {u32 cur,max}) */
        if (!uptr_ok((void*)b,8)) { ret=-EFAULT; break; }
        uint32_t *rl=(uint32_t*)b; rl[0]=rl[1]=(a==7)?1024u:0xFFFFFFFFu; ret=0; break; }
    case 340: { /* prlimit64(pid, resource, new, old): old is {u64 cur,max} */
        if (d){ if (!uptr_ok((void*)d,16)) { ret=-EFAULT; break; } uint64_t *o=(uint64_t*)d; o[0]=o[1]=(b==7)?1024ull:0xFFFFFFFFFFFFFFFFull; }
        ret=0; break; }
    case 37: ret=do_kill_sig((int)a,(int)b); break;
    case 238: ret=do_tgkill(0,(int)a,(int)b); break;     /* tkill */
    case 270: ret=do_tgkill((int)a,(int)b,(int)c); break; /* tgkill */
    case 38: if(!ustr_ok((char*)a)||!ustr_ok((char*)b)){ret=-EFAULT;break;} ret=vfs_rename((char*)a,(char*)b); break;
    case 302: case 353: { if(!ustr_ok((char*)b)||!ustr_ok((char*)d)){ret=-EFAULT;break;} ret=vfs_rename((char*)b,(char*)d); break; }
    case 39: { if(!ustr_ok((char*)a)){ret=-EFAULT;break;} ret=vfs_create((char*)a,current->g->cwd,T_DIR,b&~current->g->umask&07777)?0:-EEXIST; break; }
    case 296: { if(!ustr_ok((char*)b)){ret=-EFAULT;break;} struct inode *bs=at_base((int)a,(char*)b); if(!bs){ret=-EBADF;break;}
        ret=vfs_create((char*)b,bs,T_DIR,c&~current->g->umask&07777)?0:-EEXIST; break; }
    case 83: { if(!ustr_ok((char*)a)||!ustr_ok((char*)b)){ret=-EFAULT;break;} ret=vfs_symlink((char*)a,(char*)b,current->g->cwd); break; }
    case 304: { if(!ustr_ok((char*)a)||!ustr_ok((char*)c)){ret=-EFAULT;break;} struct inode *bs=at_base((int)b,(char*)c); ret=bs?vfs_symlink((char*)a,(char*)c,bs):-EBADF; break; }
    case 85: { if(!ustr_ok((char*)a)||!uptr_ok((void*)b,c)){ret=-EFAULT;break;} ret=vfs_readlink((char*)a,current->g->cwd,(char*)b,(int)c); break; }
    case 305: { if(!ustr_ok((char*)b)||!uptr_ok((void*)c,d)){ret=-EFAULT;break;} struct inode *bs=at_base((int)a,(char*)b); ret=bs?vfs_readlink((char*)b,bs,(char*)c,(int)d):-EBADF; break; }
    case 9: { if(!ustr_ok((char*)a)||!ustr_ok((char*)b)){ret=-EFAULT;break;}
        ret=vfs_link((char*)a,(char*)b,current->g->cwd); break; }
    case 303: { if(!ustr_ok((char*)b)||!ustr_ok((char*)d)){ret=-EFAULT;break;}
        struct inode *bs=at_base((int)a,(char*)b); ret=bs?vfs_link((char*)b,(char*)d,bs):-EBADF; break; }
    case 33: { if(!ustr_ok((char*)a)){ret=-EFAULT;break;} struct inode *i=vfs_lookup((char*)a,current->g->cwd); ret=!i?-ENOENT:(int)mode_ok(i,(int)b); break; }
    case 307: { if(!ustr_ok((char*)b)){ret=-EFAULT;break;} struct inode *bs=at_base((int)a,(char*)b); struct inode *i=bs?vfs_lookup((char*)b,bs):NULL; ret=!i?-ENOENT:(int)mode_ok(i,(int)c); break; }
    case 60: { int old=current->g->umask; current->g->umask=a&0777; ret=old; break; }
    case 41: { struct file *f=getf(a); if(!f){ret=-EBADF;break;} file_get(f); int fd=fd_alloc(f); if(fd<0) file_put(f); ret=fd; break; }
    case 42: case 331: { if(!uptr_ok((void*)a,8)){ret=-EFAULT;break;}
        struct file *rf,*wf; ret=pipe_create(&rf,&wf); if(ret) break;
        int fr=fd_alloc(rf), fw=fd_alloc(wf);
        if (fr<0||fw<0){ if(fr>=0) current->g->fds[fr]=NULL; if(fw>=0) current->g->fds[fw]=NULL; file_put(rf); file_put(wf); ret=-EMFILE; break; }
        if (n==331){ if(b&0x80000){ current->g->cloexec|=(1ull<<fr)|(1ull<<fw); } if(b&O_NONBLOCK){ rf->flags|=O_NONBLOCK; wf->flags|=O_NONBLOCK; } }
        ((int*)a)[0]=fr; ((int*)a)[1]=fw; ret=0; break; }
    case 45: {
        if (a==0){ ret=(int)current->g->brk; break; }
        if (a<current->g->brk_start || a>=0x6F000000u){ ret=(int)current->g->brk; break; }
        if (a>current->g->brk && vmm_alloc_range(current->pd,current->g->brk,a-current->g->brk)){ ret=(int)current->g->brk; break; }
        if (a>current->g->brk) current->g->brk=(a+0xFFF)&~0xFFFu;
        ret=(int)a; break; }
    case 54: { struct file *f=getf(a); if(!f){ret=-EBADF;break;}
        /* generic descriptor ioctls, valid on every file type */
        if (b==0x5421){ int v=0; if(!uptr_ok((void*)c,4)){ret=-EFAULT;break;} v=*(int*)c; if(v) f->flags|=O_NONBLOCK; else f->flags&=~O_NONBLOCK; ret=0; break; }  /* FIONBIO */
        if (b==0x5451){ current->g->cloexec|=1ull<<a; ret=0; break; }                                                                                                   /* FIOCLEX */
        if (b==0x5450){ current->g->cloexec&=~(1ull<<a); ret=0; break; }                                                                                                /* FIONCLEX */
        if (b==0x5452){ ret=0; break; }                                                                                                                                 /* FIOASYNC: accepted, no SIGIO plumbing yet (nginx 1.28 treats ENOTTY as fatal when spawning workers) */
        if (!f->ops||!f->ops->ioctl){ret=-ENOTTY;break;} ret=f->ops->ioctl(f,b,c); break; }
    case 55: case 221: { struct file *f=getf(a); if(!f){ret=-EBADF;break;}
        switch (b){
        case 0: case 1030: { int fd=-EMFILE; for (int i=(int)c;i<NOFILE;i++) if(!current->g->fds[i]){ fd=i; break; }
            if (fd>=0){ file_get(f); current->g->fds[fd]=f; if(b==1030) current->g->cloexec|=1ull<<fd; else current->g->cloexec&=~(1ull<<fd); } ret=fd; break; }
        case 1: ret=(current->g->cloexec>>a)&1; break;
        case 2: if(c&1) current->g->cloexec|=1ull<<a; else current->g->cloexec&=~(1ull<<a); ret=0; break;
        case 3: ret=f->flags; break;
        case 4: f->flags=(f->flags&~(O_NONBLOCK|O_APPEND))|(c&(O_NONBLOCK|O_APPEND)); ret=0; break;
        default: ret=0; break; }
        break; }
    case 63: case 330: { struct file *f=getf(a); if(!f||b>=NOFILE){ret=-EBADF;break;}
        if (a==b){ ret=(n==330)?-EINVAL:(int)b; break; }
        file_get(f); if(current->g->fds[b]) file_put(current->g->fds[b]); current->g->fds[b]=f;
        if (n==330 && (c&0x80000)) current->g->cloexec|=1ull<<b; else current->g->cloexec&=~(1ull<<b);
        ret=(int)b; break; }
    case 66: current->sid=current->pgid=current->pid; ret=current->pid; break;
    case 57: { int pid=a?(int)a:current->pid; int pg=b?(int)b:pid; struct task *t=task_find(pid);
        if(!t){ret=-ESRCH;break;} t->pgid=pg; ret=0; break; }
    case 132: { struct task *t=a?task_find((int)a):current; ret=t?t->pgid:-ESRCH; break; }
    case 65: ret=current->pgid; break;
    case 147: { struct task *t=a?task_find((int)a):current; ret=t?t->sid:-ESRCH; break; }
    case 78: { if(a){ if(!uptr_ok((void*)a,8)){ret=-EFAULT;break;} ((uint32_t*)a)[0]=unix_now(); ((uint32_t*)a)[1]=(ticks%100)*10000; } ret=0; break; }
    case 265: case 403: { if (a>1){ret=-EINVAL;break;}
        uint32_t s,ns; put_clock((int)a,&s,&ns);
        if (n==265){ if(!uptr_ok((void*)b,8)){ret=-EFAULT;break;} ((uint32_t*)b)[0]=s; ((uint32_t*)b)[1]=ns; }
        else { if(!uptr_ok((void*)b,16)){ret=-EFAULT;break;} ((uint32_t*)b)[0]=s; ((uint32_t*)b)[1]=0; ((uint32_t*)b)[2]=ns; ((uint32_t*)b)[3]=0; }
        ret=0; break; }
    case 266: if(b&&uptr_ok((void*)b,8)){ ((uint32_t*)b)[0]=0; ((uint32_t*)b)[1]=10000000; } ret=0; break;
    case 162: case 267: case 407: {
        uint32_t req = (n==162)?a:c; if(!uptr_ok((void*)req,8)){ret=-EFAULT;break;}
        uint32_t sec=((uint32_t*)req)[0], nsec = (n==407)?((uint32_t*)req)[2]:((uint32_t*)req)[1];
        if (n!=162 && (b&1)){ uint32_t cs,cn; put_clock((int)a,&cs,&cn); int ms=pdiff(sec,nsec)-pdiff(cs,cn); if(ms<0) ms=0; sec=ms/1000; nsec=(ms%1000)*1000000; }
        sleep_ticks((sec*100)+(nsec/10000000)+((nsec%10000000)?1:0));
        ret=sig_pending(current)?-EINTR:0; break; }
    case 358+0: break;
    case 116: { if(!uptr_ok((void*)a,64)){ret=-EFAULT;break;} uint32_t *s=(uint32_t*)a; memset(s,0,64);
        s[0]=ticks/100; s[4]=pmm_total_count()*4096; s[5]=pmm_free_count()*4096; s[11]=1; { int t=0; for(int i=0;i<NTASK;i++) if(tasks[i]) t++; ((uint16_t*)s)[(10*4)/2]=t; }
        s[14]=1; ret=0; break; }
    case 122: { if(!uptr_ok((void*)a,390)){ret=-EFAULT;break;} char *u=(char*)a; memset(u,0,390);
        strcpy(u,"Nex"); strcpy(u+65,hostname_buf); strcpy(u+130,CONFIG_VERSION); strcpy(u+195,"#1 Nex"); strcpy(u+260,"i686"); strcpy(u+325,"(none)"); ret=0; break; }
    case 104: { /* setitimer(which, new, old): ITIMER_REAL only */
        if (a!=0){ ret=(b==0)?0:-EINVAL; break; }
        if (c){ if(!uptr_ok((void*)c,16)){ret=-EFAULT;break;} uint32_t *o=(uint32_t*)c; uint32_t rem=current->alarm_tick?current->alarm_tick-ticks:0;
            o[0]=current->alarm_int/100; o[1]=(current->alarm_int%100)*10000; o[2]=rem/100; o[3]=(rem%100)*10000; }
        if (b){ if(!uptr_ok((void*)b,16)){ret=-EFAULT;break;} uint32_t *n2=(uint32_t*)b;
            current->alarm_int=n2[0]*100+n2[1]/10000; uint32_t v=n2[2]*100+n2[3]/10000; if(n2[3]&&!v) v=1; current->alarm_tick=v?ticks+v:0; }
        ret=0; break; }
    case 105: { if(a!=0||!uptr_ok((void*)b,16)){ret=-EINVAL;break;} uint32_t *o=(uint32_t*)b; uint32_t rem=current->alarm_tick?current->alarm_tick-ticks:0;
        o[0]=current->alarm_int/100; o[1]=(current->alarm_int%100)*10000; o[2]=rem/100; o[3]=(rem%100)*10000; ret=0; break; }
    case 74: { if(!cred_is_root()){ret=-EPERM;break;} if(!uptr_ok((void*)a,b)||b>64){ret=-EINVAL;break;} memcpy(hostname_buf,(void*)a,b); hostname_buf[b]=0; ret=0; break; }
    case 36: ret=snapshot_write(); break;
    case 148: ret=0; break;                                                     /* fdatasync: nothing to flush */
    case 30: case 271: case 299: case 320: case 412: {                           /* utime / utimes / futimesat / utimensat / utimensat_time64 */
        struct inode *i=NULL; uint32_t path=0, times=0; int flags=0, has_times, now_all=0; uint32_t mt=unix_now();
        if (n==30){ path=a; times=b; } else if (n==271){ path=a; times=b; }
        else if (n==299){ path=b; times=c; } else { path=b; times=c; flags=(int)d; }
        if (path){ if(!ustr_ok((char*)path)){ret=-EFAULT;break;}
            struct inode *bs=(n==30||n==271)?current->g->cwd:at_base((int)a,(char*)path); if(!bs){ret=-EBADF;break;}
            i=(flags&0x100)?vfs_lookup_nofollow((char*)path,bs):vfs_lookup((char*)path,bs);
        } else { struct file *f=getf(a); if(!f||!f->ino){ret=-EBADF;break;} i=f->ino; }      /* utimensat(fd, NULL, ...) acts on the descriptor */
        if(!i){ret=-ENOENT;break;}
        has_times=times!=0;
        if (has_times){
            uint32_t len=(n==30)?8:(n==271||n==299)?16:(n==320?16:32);
            if(!uptr_ok((void*)times,len)){ret=-EFAULT;break;}
            uint32_t *w=(uint32_t*)times;
            if (n==30) mt=w[1];                                                   /* utimbuf {actime, modtime} */
            else if (n==271||n==299) mt=w[2];                                    /* timeval[2]: modification time is the second */
            else if (n==320){ if (w[3]==0x3ffffffeu) mt=i->mtime; else if (w[3]==0x3fffffffu) mt=unix_now(); else mt=w[2]; if (w[1]==0x3fffffffu && w[3]==0x3fffffffu) now_all=1; }
            else { uint32_t ns=w[6]; if (ns==0x3ffffffeu) mt=i->mtime; else if (ns==0x3fffffffu) mt=unix_now(); else mt=w[4]; if (w[2]==0x3fffffffu && ns==0x3fffffffu) now_all=1; }
            if (n==30||n==271||n==299) now_all=0;
        }
        /* setting explicit times needs ownership; "now" needs ownership or write permission */
        if (has_times && !now_all){ if (!cred_is_root() && current->g->euid!=i->uid){ ret=-EPERM; break; } }
        else if (!cred_is_root() && current->g->euid!=i->uid && vfs_access(i,2)){ ret=-EACCES; break; }
        i->mtime=mt; i->flags&=~IF_BOOT; ret=0; break; }
    case 439: { if(!ustr_ok((char*)b)){ret=-EFAULT;break;} struct inode *bs=at_base((int)a,(char*)b); struct inode *i=bs?vfs_lookup((char*)b,bs):NULL; ret=!i?-ENOENT:(int)mode_ok(i,(int)c); break; }
    case 239: { /* sendfile64(out, in, off*, count) */
        struct file *fo=getf(a), *fi=getf(b); if(!fo||!fi){ret=-EBADF;break;}
        uint32_t *offp=(uint32_t*)c; uint32_t cnt=d>65536?65536:d; static uint8_t sfbuf[16384]; int total=0;
        if (offp && !uptr_ok(offp,8)){ret=-EFAULT;break;}
        uint32_t savepos=fi->pos; if (offp) fi->pos=offp[0];
        while ((uint32_t)total<cnt){
            uint32_t chunk=cnt-total>sizeof sfbuf?sizeof sfbuf:cnt-total;
            int r2=file_read(fi,sfbuf,chunk); if(r2<=0){ if(!total) total=r2; break; }
            int w2=file_write(fo,sfbuf,r2); if(w2<0){ if(!total) total=w2; break; } total+=w2; if(w2<r2) break;
        }
        if (offp){ if (total>0) offp[0]+=total; fi->pos=savepos; }
        ret=total; break; }
    case 99: case 100: case 268: case 269: {
        uint32_t buf = (n==268||n==269)? c : b; if(!uptr_ok((void*)buf,84)){ret=-EFAULT;break;}
        uint32_t *o=(uint32_t*)buf; memset(o,0,84);
        uint32_t blocks=heap_size()/4096, bfree=(heap_size()-heap_used())/4096;
        o[0]=0x01021994; o[1]=4096;
        if (n==99||n==100){ o[2]=blocks; o[3]=bfree; o[4]=bfree; o[5]=65536; o[6]=60000; o[8]=255; o[9]=4096; }
        else { o[2]=blocks; o[4]=bfree; o[6]=bfree; o[8]=65536; o[10]=60000; o[13]=255; o[14]=4096; }
        ret=0; break; }
    case 77: { if(!uptr_ok((void*)b,72)){ret=-EFAULT;break;} memset((void*)b,0,72); ret=0; break; }
    case 125: case 219: case 143: case 118: case 158: case 186: ret=0; break;
    case 91: do_unmap(a,b); ret=0; break;
    case 192: ret=do_mmap(a,b,(int)c,(int)d,(int)e,r->ebp); break;
    case 90: { /* old_mmap: args in memory block */
        if(!uptr_ok((void*)a,24)){ret=-EFAULT;break;} uint32_t *p=(uint32_t*)a; ret=do_mmap(p[0],p[1],(int)p[2],(int)p[3],(int)p[4],p[5]/4096); break; }
    case 163: ret=do_mremap(a,b,c,(int)d); break;
    case 168: { if(!uptr_ok((void*)a,b*8)){ret=-EFAULT;break;} ret=do_poll((struct pollfd*)a,(int)b,(int)c); break; }
    case 309: case 414: { if(!uptr_ok((void*)a,b*8)){ret=-EFAULT;break;} int ms=-1;
        if (c){ if(!uptr_ok((void*)c,16)){ret=-EFAULT;break;} uint32_t *t=(uint32_t*)c; ms = n==414 ? pdiff(t[0],t[2]) : pdiff(t[0],t[1]); }
        ret=do_poll((struct pollfd*)a,(int)b,ms); break; }
    case 142: { int ms=-1; if (e){ if(!uptr_ok((void*)e,8)){ret=-EFAULT;break;} ms=(int)(((uint32_t*)e)[0]*1000+((uint32_t*)e)[1]/1000); }
        ret=do_select((int)a,b,c,d,ms); break; }
    case 308: case 413: { int ms=-1; if (e){ if(!uptr_ok((void*)e,16)){ret=-EFAULT;break;} uint32_t *t=(uint32_t*)e; ms= n==413 ? pdiff(t[0],t[2]) : pdiff(t[0],t[1]); }
        ret=do_select((int)a,b,c,d,ms); break; }
    case 145: ret=rw_iov((int)a,b,(int)c,0); break;
    case 146: ret=rw_iov((int)a,b,(int)c,1); break;
    case 180: { struct file *f=getf(a); if(!f||!f->ino||f->ino->type!=T_REG){ret=-ESPIPE;break;} if(!uptr_ok((void*)b,c)){ret=-EFAULT;break;}
        uint32_t sv=f->pos; f->pos=d; ret=file_read(f,(void*)b,c); f->pos=sv; break; }
    case 181: { struct file *f=getf(a); if(!f||!f->ino||f->ino->type!=T_REG){ret=-ESPIPE;break;} if(!uptr_ok((void*)b,c)){ret=-EFAULT;break;}
        uint32_t sv=f->pos; f->pos=d; ret=file_write(f,(void*)b,c); f->pos=sv; break; }
    case 92: { if(!ustr_ok((char*)a)){ret=-EFAULT;break;} struct inode *i=vfs_lookup((char*)a,current->g->cwd); ret=!i?-ENOENT:vfs_access(i,2)?-EACCES:vfs_truncate(i,b); break; }
    case 93: case 194: { struct file *f=getf(a); if(!f||!f->ino){ret=-EBADF;break;} ret=vfs_truncate(f->ino,b); break; }
    case 193: { if(!ustr_ok((char*)a)){ret=-EFAULT;break;} struct inode *i=vfs_lookup((char*)a,current->g->cwd); ret=i?vfs_truncate(i,b):-ENOENT; break; }
    case 195: ret=stat_common(-100,a,b,0); break;
    case 196: ret=stat_common(-100,a,b,1); break;
    case 197: ret=fstat_common((int)a,b); break;
    case 300: { if (c==0 && 0) break; if (e&0x1000 /*AT_EMPTY_PATH*/ ){ char *p=(char*)b; if(uptr_ok(p,1)&&p[0]==0){ ret=fstat_common((int)a,c); break; } }
        ret=stat_common((int)a,b,c,(d&0x100)?1:0); break; }
    case 383: { /* statx(dirfd, path, flags, mask, buf) */
        if (!uptr_ok((void*)e,256)){ret=-EFAULT;break;}
        uint8_t st[96]; int rr;
        if ((c&0x1000) && uptr_ok((void*)b,1) && *(char*)b==0){
            struct file *f=getf(a); if(!f){ret=-EBADF;break;}
            if (f->ino) vfs_fill_stat64(f->ino,st); else { memset(st,0,96); *(uint32_t*)(st+16)=S_IFIFO|0600; *(uint32_t*)(st+20)=1; *(uint32_t*)(st+52)=4096; }
            rr=0;
        } else {
            if(!ustr_ok((char*)b)){ret=-EFAULT;break;}
            struct inode *bs=at_base((int)a,(char*)b); if(!bs){ret=-EBADF;break;}
            struct inode *i=(c&0x100)?vfs_lookup_nofollow((char*)b,bs):vfs_lookup((char*)b,bs);
            if(!i){ret=-ENOENT;break;} vfs_fill_stat64(i,st); rr=0;
        }
        uint8_t *o=(uint8_t*)e; memset(o,0,256);
        *(uint32_t*)(o+0)=0x7FF; *(uint32_t*)(o+4)=4096; *(uint32_t*)(o+16)=1; *(uint32_t*)(o+20)=*(uint32_t*)(st+24); *(uint32_t*)(o+24)=*(uint32_t*)(st+28);
        *(uint16_t*)(o+28)=(uint16_t)*(uint32_t*)(st+16); *(uint32_t*)(o+32)=*(uint32_t*)(st+88);
        *(uint32_t*)(o+40)=*(uint32_t*)(st+44); *(uint32_t*)(o+48)=*(uint32_t*)(st+56);
        *(uint32_t*)(o+64)=*(uint32_t*)(st+64); *(uint32_t*)(o+96)=*(uint32_t*)(st+80); *(uint32_t*)(o+112)=*(uint32_t*)(st+72);
        { uint32_t rd=*(uint32_t*)(st+32); *(uint32_t*)(o+128)=rd>>8; *(uint32_t*)(o+132)=rd&0xFF; }
        ret=rr; break; }
    case 220: { struct file *f=getf(a); if(!f){ret=-EBADF;break;} if(!uptr_ok((void*)b,c)){ret=-EFAULT;break;} ret=vfs_getdents64(f,(uint8_t*)b,(int)c); break; }
    case 183: { if(!uptr_ok((void*)a,b)){ret=-EFAULT;break;} int r2=vfs_getcwd(current->g->cwd,(char*)a,(int)b); ret=r2?r2:(int)strlen((char*)a)+1; break; }
    case 21: { if(!cred_is_root()){ret=-EPERM;break;} if(!ustr_ok((char*)b)){ret=-EFAULT;break;} const char *ty=(c&&ustr_ok((char*)c))?(char*)c:""; ret=do_mount(a&&ustr_ok((char*)a)?(char*)a:"",(char*)b,ty); break; }
    case 52: ret=0; break;
    case 88: { if(!cred_is_root()){ret=-EPERM;break;} if (b==0x28121969u || b==672274793u){ if(c==0x01234567u) acpi_reboot(); else if(c==0x4321FEDCu||c==0xCDEF0123u) acpi_poweroff(); ret=0; } else ret=-EINVAL; break; }
    case 242: { /* sched_getaffinity: one CPU */ if (b>=4 && uptr_ok((void*)c,4)){ *(uint32_t*)c=1; ret=4; } else ret=-EINVAL; break; }
    case 103: { if(a==3||a==4||a==2){ if(!uptr_ok((void*)b,c)){ret=-EFAULT;break;} ret=klog_read((char*)b,(int)c); } else ret=0; break; }
    case 355: { if(!uptr_ok((void*)a,b)){ret=-EFAULT;break;} uint8_t *o=(uint8_t*)a; static uint32_t s=2463534242u;
        for(uint32_t i=0;i<b;i++){ s^=s<<13; s^=s>>17; s^=s<<5; o[i]=(uint8_t)(s^ticks); } ret=(int)b; break; }
    case 243: { /* set_thread_area */
        if(!uptr_ok((void*)a,16)){ret=-EFAULT;break;} uint32_t *u=(uint32_t*)a;
        current->tls_base=u[1]; gdt_set_tls(u[1]); u[0]=6; ret=0; break; }
    case 258: current->clear_tid=a; ret=current->pid; break;   /* set_tid_address */
    case 311: ret=0; break;
    case 240: ret=do_futex(a,(int)b,c,d,e,r->ebp); break;
    case 422: ret=do_futex64(a,(int)b,c,d,e,r->ebp,1); break;   /* futex_time64 */
    case 29: ret=-EINVAL; break;
    case 27: { uint32_t old=current->alarm_tick? (current->alarm_tick-ticks+99)/100 : 0; current->alarm_tick = a? ticks+a*100 : 0; ret=(int)old; break; }
    case 174: { /* rt_sigaction */
        if (a<1||a>32||a==9||a==19){ret=-EINVAL;break;}
        if (e!=8 && d!=8){ ret=-EINVAL; break; }
        struct sigact *sa=&current->g->sa[a];
        if (c){ if(!uptr_ok((void*)c,20)){ret=-EFAULT;break;} memcpy((void*)c,sa,20); }
        if (b){ if(!uptr_ok((void*)b,20)){ret=-EFAULT;break;} memcpy(sa,(void*)b,20);
            if (sa->handler==1 || (sa->handler==0 && (a==17||a==18||a==23||a==28))) current->sigpend&=~(1u<<a); }
        ret=0; break; }
    case 175: { /* rt_sigprocmask */
        if (c && !uptr_ok((void*)c,8)){ret=-EFAULT;break;}
        if (c) ((uint32_t*)c)[0]=current->sigmask, ((uint32_t*)c)[1]=0;
        if (b){ if(!uptr_ok((void*)b,8)){ret=-EFAULT;break;} uint32_t m=((uint32_t*)b)[0]&~((1u<<9)|(1u<<19));
            if (a==0) current->sigmask|=m; else if (a==1) current->sigmask&=~m; else if (a==2) current->sigmask=m; else {ret=-EINVAL;break;} }
        ret=0; break; }
    case 176: { if(!uptr_ok((void*)a,8)){ret=-EFAULT;break;} ((uint32_t*)a)[0]=current->sigpend&current->sigmask; ((uint32_t*)a)[1]=0; ret=0; break; }
    case 179: { uint32_t old=current->sigmask; if(!uptr_ok((void*)a,8)){ret=-EFAULT;break;} current->sigmask=((uint32_t*)a)[0]&~((1u<<9)|(1u<<19));
        uint32_t fl=irq_save(); while(!sig_pending(current)){ current->wchan=&poll_chan; current->wake_tick=0; current->state=T_SLEEP; schedule(); current->wchan=NULL; } irq_restore(fl);
        current->sigmask=old; ret=-EINTR; break; }
    case 173: ret=sys_sigreturn(r); break;
    case 119: ret=sys_sigreturn_old(r); break;
    case 102: ret=net_socketcall((int)a,(uint32_t*)b); break;
    case 359: case 360: case 361: case 362: case 363: case 364: case 365: case 366: case 367: case 368: case 369: case 370: case 371: case 372: case 373: {
        static const uint8_t map[]={1,8,2,3,4,18,15,14,6,7,11,16,12,17,13};
        uint32_t ka[6]={a,b,c,d,e,r->ebp}; ret=net_socketcall_k(map[n-359],ka); break; }
    case 177: { uint32_t fl=irq_save(); (void)fl; ret=-EAGAIN; irq_restore(fl); break; }
    /* ---- nex private ---- */
    case 1002: { if(!uptr_ok((void*)a,b*sizeof(struct psinfo))){ret=-EFAULT;break;}
        struct psinfo *o=(struct psinfo*)a; int k=0;
        for (int i=0;i<NTASK && k<(int)b;i++){ struct task *t=tasks[i]; if(!t) continue;
            o[k].pid=t->pid; o[k].ppid=t->ppid; o[k].state=t->state; o[k].ticks=t->cpu_ticks; strncpy(o[k].name,t->name,15); o[k].name[15]=0; k++; }
        ret=k; break; }
    case 1003: { if(!uptr_ok((void*)a,sizeof(struct meminfo))){ret=-EFAULT;break;}
        struct meminfo *m=(struct meminfo*)a; m->total_pages=pmm_total_count(); m->free_pages=pmm_free_count();
        m->heap_used=heap_used(); m->heap_size=heap_size(); m->ticks=ticks; int t=0; for(int i=0;i<NTASK;i++) if(tasks[i]) t++; m->ntasks=t; ret=0; break; }
    case 1030: {
        if (!fbi.phys){ ret=-ENOSYS; break; }
        if (!uptr_ok((void*)a,sizeof fbi)){ ret=-EFAULT; break; }
        uint32_t sz=gpu_present()?gpu_vram():fbi.pitch*fbi.height;
        for (uint32_t o=0;o<sz;o+=PAGE_SIZE) vmm_map(current->pd,USER_FB_BASE+o,fbi.phys+o,PTE_W|PTE_U|PTE_NOFREE|fb_pte_flags);
        memcpy((void*)a,&fbi,sizeof fbi); ret=(int)USER_FB_BASE; break; }
    default:
        if (sys_trace) klogf("[sys] unimplemented %d (pid %d %s)\n",n,current->pid,current->name);
        break;
    }
    r->eax=(uint32_t)ret;
#if CONFIG_BOOT_TRACE
    { static int nsc; if (nsc<24 && current && current->pid>=1 && cmdline_has("debug")){ nsc++; klogf("[sc] pid %d %s: syscall %u(%x,%x,%x) = %d\n",current->pid,current->name,n,a,b,c,ret); } }
#endif
#if CONFIG_HEAP_DEBUG
    { static int hc_done; static uint32_t hc_n; extern int heap_corrupt(void); extern uint32_t heap_bad_addr; if (!hc_done && (++hc_n&63)==0 && heap_corrupt()){ hc_done=1; { uint32_t sp; asm volatile("mov %%esp,%0":"=r"(sp)); klogf("[heap] CORRUPTED after syscall %u(%x,%x,%x,%x)=%d in pid %d %s; bad header at %08x (heap %08x..), kstack %08x-%08x, esp %08x (depth %u bytes)\n",n,a,b,c,d,ret,current->pid,current->name,heap_bad_addr,(uint32_t)0,(uint32_t)current->kstack,(uint32_t)current->kstack+KSTACK,sp,(uint32_t)current->kstack+KSTACK-sp); } } }
#endif
}
