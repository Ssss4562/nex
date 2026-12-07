#include "kernel.h"

static struct inode *root;

static struct inode *inode_new(const char *name, int type, uint32_t mode){
    struct inode *n=kzalloc(sizeof *n); if(!n) return NULL;
    strncpy(n->name,name,31); n->type=type; n->mode=mode; n->mtime=unix_now();
    if (current){ n->uid=current->g->euid; n->gid=current->g->egid; }          /* the creator owns it (root while booting) */
    return n;
}
/* Files from the initrd are served straight out of the initrd memory ("borrowed": data != NULL, cap == 0). The first write or
   truncate gives the inode its own heap copy, so the rootfs needs no second copy in RAM. */
static void inode_free(struct inode *n){ if (n->data && n->cap) kfree(n->data); kfree(n); }
static int inode_own(struct inode *i){
    if (!i->data || i->cap) return 0;
    uint32_t nc=i->size<256?256:i->size; uint8_t *nd=kmalloc(nc); if(!nd) return -ENOSPC;
    memcpy(nd,i->data,i->size); i->data=nd; i->cap=nc; return 0;
}
static struct inode *child_find(struct inode *d, const char *name, int len){
    for (struct inode *c=d->child;c;c=c->next)
        if ((int)strlen(c->name)==len && !memcmp(c->name,name,len)) return c;
    return NULL;
}
static void link_child(struct inode *d, struct inode *c){
    c->parent=d; c->next=NULL;
    if (!d->child) d->child=c; else { struct inode *l=d->child; while(l->next) l=l->next; l->next=c; }
}
static void unlink_child(struct inode *n){
    struct inode *p=n->parent;
    if (p->child==n) p->child=n->next;
    else { struct inode *c=p->child; while(c->next!=n) c=c->next; c->next=n->next; }
}

static struct inode *lookup_from(struct inode *start, const char *path, int follow_last, int depth){
    if (depth>8) return NULL;
    struct inode *cur=(path[0]=='/')?root:(start?start:root);
    const char *p=path;
    while (*p=='/') p++;
    while (*p){
        const char *s=p; while(*p && *p!='/') p++;
        int len=p-s;
        const char *q=p; while(*q=='/') q++;
        int is_last=(*q==0);
        if (len==1 && s[0]=='.'){ p=q; continue; }
        if (len==2 && s[0]=='.' && s[1]=='.'){ if(cur->parent) cur=cur->parent; p=q; continue; }
        if (cur->type!=T_DIR) return NULL;
        if (current && current->g->euid && vfs_access(cur,1)) return NULL;       /* no search permission on this directory */
        struct inode *c=child_find(cur,s,len);
        if (!c) return NULL;
        if (c->type==T_LNK && (!is_last || follow_last || *p=='/')){
            if (!c->data) return NULL;
            c=lookup_from(cur,(const char*)c->data,1,depth+1);
            if (!c) return NULL;
        }
        cur=c; p=q;
    }
    return cur;
}
/* resolve all but the last component; returns containing dir */
static struct inode *walk_parent(const char *path, struct inode *cwd, const char **last, int *llen){
    int n=strlen(path);
    while (n>1 && path[n-1]=='/') n--;
    int i=n; while (i>0 && path[i-1]!='/') i--;
    *last=path+i; *llen=n-i;
    char dir[128];
    if (i==0) return cwd?cwd:root;
    if (i>127) i=127;
    memcpy(dir,path,i); dir[i]=0;
    struct inode *d=lookup_from(cwd,dir,1,0);
    return d;
}
struct inode *vfs_lookup(const char *path, struct inode *cwd){
    if (!strncmp(path,"/proc",5)) proc_refresh();
    return lookup_from(cwd,path,1,0);
}
struct inode *vfs_lookup_nofollow(const char *path, struct inode *cwd){
    if (!strncmp(path,"/proc",5)) proc_refresh();
    return lookup_from(cwd,path,0,0);
}
struct inode *vfs_create(const char *path, struct inode *cwd, int type, uint32_t mode){
    const char *last; int ll;
    struct inode *par=walk_parent(path,cwd,&last,&ll);
    if (!par || par->type!=T_DIR || ll==0 || ll>31) return NULL;
    if (child_find(par,last,ll)) return NULL;
    char nm[32]; memcpy(nm,last,ll); nm[ll]=0;
    if (!strcmp(nm,".")||!strcmp(nm,"..")) return NULL;
    if (vfs_access(par,3)) return NULL;                                        /* need write + search on the directory */
    struct inode *n=inode_new(nm,type,mode); if(!n) return NULL;
    if (par->mode&S_ISGID){ n->gid=par->gid; if (type==T_DIR) n->mode|=S_ISGID; }   /* setgid directories pass their group on */
    link_child(par,n); return n;
}
struct inode *vfs_mkdev(const char *path, const struct fops *ops, void *priv){
    struct inode *n=vfs_create(path,NULL,T_DEV,0666); if(!n) return NULL;
    n->ops=ops; n->priv=priv; return n;
}
int vfs_symlink(const char *target, const char *path, struct inode *cwd){
    struct inode *n=vfs_create(path,cwd,T_LNK,0777); if(!n) return -EEXIST;
    int l=strlen(target); n->data=kmalloc(l+1); if(!n->data) return -ENOMEM;
    memcpy(n->data,target,l+1); n->size=l; n->cap=l+1; return 0;
}
/* link(2): Nex has no link counts, so a second name is a byte-for-byte copy of the
   inode. The visible contract the callers rely on (passwd(1) keeping /etc/shadow-,
   the backup surviving edits to the original) holds; mutating one name does not
   follow the other, which no program in this rootfs depends on. */
int vfs_link(const char *oldpath, const char *newpath, struct inode *cwd){
    struct inode *src=vfs_lookup(oldpath,cwd);
    if (!src) return -ENOENT;
    if (src->type==T_DIR) return -EPERM;
    const char *last; int ll;
    struct inode *par=walk_parent(newpath,cwd,&last,&ll);
    if (!par) return -ENOENT;
    if (par->type!=T_DIR) return -ENOTDIR;
    if (ll<=0 || ll>31) return -ENAMETOOLONG;
    if (child_find(par,last,ll)) return -EEXIST;
    struct inode *n=vfs_create(newpath,cwd,src->type,src->mode); if(!n) return -EIO;
    if (src->type==T_REG || src->type==T_LNK){
        if (src->size){
            n->data=kmalloc(src->size); if(!n->data) return -ENOMEM;
            memcpy(n->data,src->data,src->size); n->cap=n->size=src->size;
        }
    } else if (src->type==T_DEV){
        n->ops=src->ops; n->priv=src->priv;
    }
    n->mtime=src->mtime;
    return 0;
}
int vfs_readlink(const char *path, struct inode *cwd, char *buf, int n){
    struct inode *i=vfs_lookup_nofollow(path,cwd); if(!i) return -ENOENT;
    if (i->type!=T_LNK) return -EINVAL;
    int l=i->size<(uint32_t)n?(int)i->size:n; memcpy(buf,i->data,l); return l;
}

struct file *file_alloc(void){ struct file *f=kzalloc(sizeof *f); if(f) f->ref=1; return f; }
void file_get(struct file *f){ f->ref++; }
void file_put(struct file *f){
    if (--f->ref>0) return;
    if (f->ops && f->ops->close) f->ops->close(f);
    if (f->ino){
        f->ino->nopen--;
        if (f->ino->unlinked && f->ino->nopen<=0) inode_free(f->ino);
    }
    kfree(f);
}
int vfs_open_at(struct inode *cwd, const char *path, int flags, int mode, struct file **out){
    struct inode *n=vfs_lookup(path,cwd); int created=0;
    if (n && (flags&O_CREAT) && (flags&0x80)) return -EEXIST;
    if (!n){
        if (!(flags&O_CREAT)) return -ENOENT;
        n=vfs_create(path,cwd,T_REG,mode&~(current?current->g->umask:022)&07777);
        if (!n){ const char *l; int ll; struct inode *par=walk_parent(path,cwd,&l,&ll); return (par && par->type==T_DIR && vfs_access(par,3))?-EACCES:-ENOENT; }
        created=1;
    }
    if (!created && !(flags&0x200000 /*O_PATH*/)){
        int want=((flags&3)==O_RDONLY)?4:((flags&3)==O_WRONLY)?2:6; if (flags&O_TRUNC) want|=2;
        if (vfs_access(n,want)) return -EACCES;
    }
    if (n->type==T_SOCK) return -ENXIO;
    if ((flags&0x10000) && n->type!=T_DIR) return -ENOTDIR;
    if (n->type==T_DIR && (flags&3)) return -EISDIR;
    if (n->type==T_REG && (flags&O_TRUNC) && (flags&3)){ n->size=0; n->mtime=unix_now(); n->flags&=~IF_BOOT; }
    struct file *f=file_alloc(); if(!f) return -ENOMEM;
    f->ino=n; f->flags=flags&~0x80000; f->ops=n->ops; n->nopen++;
    if (n->type==T_REG && (flags&O_APPEND)) f->pos=n->size;
    *out=f; return 0;
}
int vfs_open(const char *path, int flags, struct file **out){
    return vfs_open_at(current?current->g->cwd:NULL,path,flags,0644,out);
}
int file_read(struct file *f, void *b, size_t n){
    if (f->ops && f->ops->read) return f->ops->read(f,b,n);
    if (!f->ino) return -EBADF;
    if (f->ino->type==T_DIR) return -EISDIR;
    if (f->ino->type!=T_REG) return -EINVAL;
    if ((f->flags&3)==O_WRONLY) return -EBADF;
    struct inode *i=f->ino;
    if (f->pos>=i->size) return 0;
    if (n>i->size-f->pos) n=i->size-f->pos;
    memcpy(b,i->data+f->pos,n); f->pos+=n; return (int)n;
}
int file_write(struct file *f, const void *b, size_t n){
    if (f->ops && f->ops->write) return f->ops->write(f,b,n);
    if (!f->ino || f->ino->type!=T_REG) return -EINVAL;
    if ((f->flags&3)==O_RDONLY) return -EBADF;
    struct inode *i=f->ino;
    if (f->flags&O_APPEND) f->pos=i->size;
    uint32_t end=f->pos+n;
    if (inode_own(i)) return -ENOSPC;
    if (end>i->cap){
        uint32_t nc=i->cap?i->cap:256; while(nc<end) nc*=2;
        uint8_t *nd=krealloc(i->data,nc); if(!nd) return -ENOSPC;
        i->data=nd; i->cap=nc;
    }
    if (f->pos>i->size) memset(i->data+i->size,0,f->pos-i->size);
    memcpy(i->data+f->pos,b,n); f->pos=end;
    if (end>i->size) i->size=end;
    i->mtime=unix_now(); i->flags&=~IF_BOOT;
    return (int)n;
}
int vfs_truncate(struct inode *i, uint32_t len){
    if (i->type!=T_REG) return -EINVAL;
    if (inode_own(i)) return -ENOSPC;
    if (len>i->cap){
        uint32_t nc=i->cap?i->cap:256; while(nc<len) nc*=2;
        uint8_t *nd=krealloc(i->data,nc); if(!nd) return -ENOSPC; i->data=nd; i->cap=nc;
    }
    if (len>i->size) memset(i->data+i->size,0,len-i->size);
    i->size=len; i->mtime=unix_now(); i->flags&=~IF_BOOT; return 0;
}
int file_poll(struct file *f){
    if (f->ops && f->ops->poll) return f->ops->poll(f);
    return POLLIN|POLLOUT;
}
int vfs_unlink(const char *path){
    struct inode *n=vfs_lookup_nofollow(path,current?current->g->cwd:NULL);
    if (!n) return -ENOENT;
    if (n==root || !n->parent) return -EPERM;
    if (n->type==T_DIR && n->child) return -ENOTEMPTY;
    if (vfs_access(n->parent,3)) return -EACCES;
    if (!vfs_sticky_ok(n->parent,n)) return -EPERM;
    vfs_record_whiteout(n);
    unlink_child(n);
    if (n->nopen>0) n->unlinked=1; else inode_free(n);
    return 0;
}
int vfs_rename(const char *a, const char *b){
    struct inode *cwd=current?current->g->cwd:NULL;
    struct inode *n=vfs_lookup_nofollow(a,cwd); if(!n||!n->parent) return -ENOENT;
    struct inode *dst=vfs_lookup_nofollow(b,cwd);
    const char *last; int ll; struct inode *np;
    if (dst && dst->type==T_DIR && n->type!=T_DIR){ np=dst; last=n->name; ll=strlen(n->name); }
    else { np=walk_parent(b,cwd,&last,&ll); }
    if (!np || np->type!=T_DIR || ll==0 || ll>31) return -ENOENT;
    if (dst && dst==n) return 0;
    if (vfs_access(n->parent,3) || vfs_access(np,3)) return -EACCES;
    if (!vfs_sticky_ok(n->parent,n) || (dst && !vfs_sticky_ok(np,dst))) return -EPERM;
    if (dst && !(dst->type==T_DIR && n->type!=T_DIR)){ int r=vfs_unlink(b); if(r) return r; }
    vfs_record_whiteout(n);
    unlink_child(n);
    char nm[32]; memcpy(nm,last,ll); nm[ll]=0; strcpy(n->name,nm); n->flags&=~IF_BOOT;
    link_child(np,n); return 0;
}
int vfs_getcwd(struct inode *cwd, char *buf, int n){
    char tmp[256]; int pos=255; tmp[pos]=0;
    if (cwd==root || !cwd){ strcpy(buf,"/"); return 0; }
    while (cwd && cwd!=root){
        int l=strlen(cwd->name); if (pos-l-1<0) return -ERANGE;
        pos-=l; memcpy(tmp+pos,cwd->name,l); tmp[--pos]='/'; cwd=cwd->parent;
    }
    if ((int)strlen(tmp+pos)+1>n) return -ERANGE;
    strcpy(buf,tmp+pos); return 0;
}
static int dt_type(int t){ return t==T_DIR?4 : t==T_REG?8 : t==T_DEV?2 : t==T_SOCK?12 : t==T_LNK?10 : 0; }
int vfs_getdents64(struct file *f, uint8_t *buf, int bytes){
    if (!f->ino || f->ino->type!=T_DIR) return -ENOTDIR;
    int off=0;
    for (;;){
        uint32_t idx=f->pos; const char *name; int type; uint32_t ino;
        if (idx==0){ name="."; type=T_DIR; ino=(uint32_t)f->ino>>4; }
        else if (idx==1){ name=".."; type=T_DIR; ino=(uint32_t)(f->ino->parent?f->ino->parent:f->ino)>>4; }
        else {
            struct inode *c=f->ino->child;
            for (uint32_t j=2;j<idx && c;j++) c=c->next;
            if (!c) break;
            name=c->name; type=c->type; ino=(uint32_t)c>>4;
        }
        int nl=strlen(name); int rl=(19+nl+1+7)&~7;
        if (off+rl>bytes){ if (off==0) return -EINVAL; break; }
        uint8_t *e=buf+off; memset(e,0,rl);
        *(uint32_t*)(e+0)=ino; *(uint32_t*)(e+8)=idx+1; *(uint16_t*)(e+16)=rl; e[18]=dt_type(type);
        memcpy(e+19,name,nl);
        off+=rl; f->pos++;
    }
    return off;
}
void vfs_fill_stat64(struct inode *n, uint8_t *o){
    memset(o,0,96);
    uint32_t mode=n->mode&07777;
    switch (n->type){ case T_REG: mode|=S_IFREG; break; case T_DIR: mode|=S_IFDIR; break; case T_DEV: mode|=S_IFCHR; break;
        case T_SOCK: mode|=S_IFSOCK; break; case T_LNK: mode|=S_IFLNK; break; }
    uint32_t ino=(uint32_t)n>>4;
    *(uint32_t*)(o+12)=ino; *(uint32_t*)(o+16)=mode; *(uint32_t*)(o+20)=1; *(uint32_t*)(o+24)=n->uid; *(uint32_t*)(o+28)=n->gid;
    if (n->type==T_DEV){
        uint32_t rd = !strcmp(n->name,"console")?(5<<8|1) : !strcmp(n->name,"tty")?(5<<8|0) : !strcmp(n->name,"null")?(1<<8|3) :
                      !strcmp(n->name,"zero")?(1<<8|5) : !strcmp(n->name,"urandom")?(1<<8|9) : !strcmp(n->name,"fb0")?(29<<8) : (10<<8|1);
        *(uint32_t*)(o+32)=rd;
    }
    *(uint32_t*)(o+44)=n->size; *(uint32_t*)(o+52)=4096; *(uint32_t*)(o+56)=(n->size+511)/512;
    *(uint32_t*)(o+64)=n->mtime; *(uint32_t*)(o+72)=n->mtime; *(uint32_t*)(o+80)=n->mtime;
    *(uint32_t*)(o+88)=ino;
}
int vfs_write_file(const char *path, const void *data, size_t n){
    struct inode *i=vfs_lookup(path,NULL);
    if (!i){ i=vfs_create(path,NULL,T_REG,0644); if(!i) return -1; }
    if (n){ i->data=kmalloc(n); if(!i->data) return -1; memcpy(i->data,data,n); i->cap=i->size=n; }
    return 0;
}

static char whiteouts[128][96]; static int nwhite;
static int inode_path(struct inode *n, char *out, int cap){
    char tmp[256]; int pos=255; tmp[pos]=0;
    while (n && n!=root){ int l=strlen(n->name); if(pos-l-1<0) return -1; pos-=l; memcpy(tmp+pos,n->name,l); tmp[--pos]='/'; n=n->parent; }
    if (pos==255){ strcpy(out,"/"); return 0; }
    if ((int)strlen(tmp+pos)+1>cap) return -1; strcpy(out,tmp+pos); return 0;
}
void vfs_record_whiteout(struct inode *n){
    if (!(n->flags&IF_BOOT) || nwhite>=128) return;
    char p[96]; if (inode_path(n,p,sizeof p)==0 && strncmp(p,"/tmp",4) && strncmp(p,"/run",4) && strncmp(p,"/proc",5)){ strcpy(whiteouts[nwhite++],p); }
}
static int excluded(const char *p){
    static const char *ex[]={"/proc","/dev","/run","/tmp","/sys","/var/run","/mnt"};
    for (unsigned i=0;i<sizeof ex/sizeof *ex;i++){ int l=strlen(ex[i]); if (!strncmp(p,ex[i],l) && (p[l]==0||p[l]=='/')) return 1; }
    return 0;
}
static void walk_snap(struct inode *d, const char *path, void (*cb)(const char*,struct inode*,void*), void *ctx){
    for (struct inode *c=d->child;c;c=c->next){
        char p[256]; int l=strlen(path); if (l+strlen(c->name)+2>sizeof p) continue;
        strcpy(p,path); if (l>1) strcat(p,"/"); strcat(p,c->name);
        if (excluded(p)) continue;
        if (c->type==T_DIR){ if (!(c->flags&IF_BOOT)) cb(p,c,ctx); walk_snap(c,p,cb,ctx); }
        else if ((c->type==T_REG||c->type==T_LNK) && !(c->flags&IF_BOOT)) cb(p,c,ctx);
    }
}
void vfs_walk_snapshot(void (*cb)(const char*,struct inode*,void*), void *ctx){
    for (int i=0;i<nwhite;i++){ struct inode *fake=NULL; (void)fake; cb(whiteouts[i],NULL,ctx); }
    walk_snap(root,"/",cb,ctx);
}
int vfs_apply_record(const char *path, uint32_t mode, uint32_t uid, uint32_t gid, const uint8_t *data, uint32_t sz){
    struct inode *ex=vfs_lookup_nofollow(path,NULL);
    if (mode==0xFFFF0000u){ if (ex && ex->parent){ unlink_child(ex); if (ex->nopen>0) ex->unlinked=1; else inode_free(ex); } return 0; }
    if ((mode&0xF000)==0x4000){ if(!ex){ ex=vfs_create(path,NULL,T_DIR,mode&07777); } if (ex){ ex->mode=(ex->mode&~07777u)|(mode&07777); ex->uid=uid; ex->gid=gid; } return 0; }
    if (ex && ex->type!=T_DIR){ unlink_child(ex); if (ex->nopen>0) ex->unlinked=1; else inode_free(ex); }
    if ((mode&0xF000)==0xA000){ char t[160]; uint32_t l=sz>159?159:sz; memcpy(t,data,l); t[l]=0; int r=vfs_symlink(t,path,NULL); struct inode *sl=vfs_lookup_nofollow(path,NULL); if (!r && sl){ sl->uid=uid; sl->gid=gid; } return r; }
    struct inode *n=vfs_create(path,NULL,T_REG,mode&07777); if(!n) return -1;
    n->uid=uid; n->gid=gid;
    if (sz){ n->data=kmalloc(sz); if(!n->data) return -1; memcpy(n->data,data,sz); n->cap=n->size=sz; }
    return 0;
}

void devices_register(void);
void vfs_init(void){
    root=inode_new("/",T_DIR,0755);
    static const char *dirs[]={"/dev","/bin","/sbin","/etc","/tmp","/root","/usr","/home","/var","/run","/proc","/sys","/mnt","/lib",
                               "/tmp/.X11-unix","/var/log","/var/lib","/var/run","/var/tmp","/var/mail"};
    for (unsigned i=0;i<sizeof dirs/sizeof *dirs;i++) vfs_create(dirs[i],NULL,T_DIR,0755);
    { struct inode *d;
      if ((d=vfs_lookup("/tmp",NULL))) d->mode=01777;                 /* world-writable with the sticky bit */
      if ((d=vfs_lookup("/tmp/.X11-unix",NULL))) d->mode=01777;
      if ((d=vfs_lookup("/var/tmp",NULL))) d->mode=01777;
      if ((d=vfs_lookup("/root",NULL))) d->mode=0700; }
    devices_register();
    proc_init();
}

static int vfs_write_file_xip(const char *path, const void *data, size_t n){
    struct inode *i=vfs_lookup(path,NULL);
    if (!i){ i=vfs_create(path,NULL,T_REG,0644); if(!i) return -1; }
    if (n){ i->data=(uint8_t*)data; i->cap=0; i->size=n; }
    return 0;
}
/* initrd: "NXRD" u32 count; {u32 pathlen, mode, size; path[pad4]; data[pad4]}* */
void initrd_load(uint32_t start, uint32_t end){
    uint32_t *h=(uint32_t*)start;
    if (end-start<8 || h[0]!=0x4452584E){ klogf("[initrd] bad magic\n"); return; }
    uint32_t cnt=h[1]; uint8_t *p=(uint8_t*)(start+8); int files=0;
    for (uint32_t i=0;i<cnt;i++){
        uint32_t pl=((uint32_t*)p)[0], mode=((uint32_t*)p)[1], sz=((uint32_t*)p)[2]; p+=12;
        char path[160]; if (pl>159) pl=159; memcpy(path,p,pl); path[pl]=0; p+=(((uint32_t*)(p-12))[0]+3)&~3u;
        if ((mode&0xF000)==0x4000){ if(!vfs_lookup(path,NULL)){ struct inode *d=vfs_create(path,NULL,T_DIR,mode&07777); if(d) d->flags|=IF_BOOT; } }
        else if ((mode&0xF000)==0xA000){ char t[160]; uint32_t l=sz>159?159:sz; memcpy(t,p,l); t[l]=0; vfs_symlink(t,path,NULL); { struct inode *l=vfs_lookup_nofollow(path,NULL); if(l) l->flags|=IF_BOOT; } }
        else { vfs_write_file_xip(path,p,sz); struct inode *n=vfs_lookup(path,NULL); if(n){ n->mode=mode&07777; n->flags|=IF_BOOT; } files++; }
        p+=(sz+3)&~3u;
    }
    klogf("[initrd] %d files loaded\n",files);
}
