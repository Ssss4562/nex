/* Users, groups and permissions: per-process credentials (uid/gid/supplementary groups, shared by all threads), the uid/gid system
   calls with Linux's rules, and the permission checks the VFS uses. Kernel-internal code (boot, kernel threads) runs as root. */
#include "kernel.h"

#define NOID 0xFFFFFFFFu
int cred_is_root(void){ return !current || current->g->euid==0; }
int cred_in_group(uint32_t gid){
    if (!current) return 1;
    struct grp *g=current->g;
    if (gid==g->egid) return 1;
    for (int i=0;i<g->ngroups;i++) if (g->groups[i]==gid) return 1;
    return 0;
}
static int access_with(const struct inode *n, int want, uint32_t uid, uint32_t gid_is_member_of){
    (void)gid_is_member_of;
    if (!current) return 0;
    struct grp *g=current->g; uint32_t m;
    if (uid==0){                                            /* root: everything except executing a file nobody can execute */
        if ((want&1) && n->type!=T_DIR && !(n->mode&0111)) return -EACCES;
        return 0;
    }
    if (uid==n->uid) m=(n->mode>>6)&7;
    else if (cred_in_group(n->gid)) m=(n->mode>>3)&7;
    else m=n->mode&7;
    (void)g;
    return ((m&(uint32_t)want)==(uint32_t)want)?0:-EACCES;
}
int vfs_access(const struct inode *n, int want){ return current?access_with(n,want,current->g->euid,0):0; }
int vfs_access_real(const struct inode *n, int want){
    if (!current) return 0;
    struct grp *g=current->g; uint32_t sg=g->egid; g->egid=g->gid; uint32_t se=g->euid; g->euid=g->uid;     /* evaluate with the real ids */
    int r=access_with(n,want,g->uid,0);
    g->euid=se; g->egid=sg; return r;
}
/* sticky directories (/tmp): only the owner of the file, the owner of the directory or root may remove or rename */
int vfs_sticky_ok(const struct inode *dir, const struct inode *victim){
    if (!(dir->mode&S_ISVTX) || cred_is_root()) return 1;
    uint32_t e=current->g->euid;
    return e==victim->uid || e==dir->uid;
}
int cred_can_signal(struct task *t){
    if (!current || current->g->euid==0 || !t) return 1;
    struct grp *s=current->g, *d=t->g;
    return s->uid==d->uid || s->uid==d->suid || s->euid==d->uid || s->euid==d->suid;
}

int vfs_chmod(struct inode *n, uint32_t mode){
    if (!cred_is_root() && current->g->euid!=n->uid) return -EPERM;
    mode&=07777;
    if (!cred_is_root() && !cred_in_group(n->gid)) mode&=~S_ISGID;       /* only members of the group may set setgid */
    n->mode=(n->mode&~07777u)|mode; n->flags&=~IF_BOOT;
    return 0;
}
int vfs_chown(struct inode *n, uint32_t uid, uint32_t gid){
    if (!cred_is_root()){
        struct grp *g=current->g;
        if (g->euid!=n->uid) return -EPERM;
        if (uid!=NOID && uid!=n->uid) return -EPERM;                        /* only root gives files away */
        if (gid!=NOID && gid!=n->gid && !cred_in_group(gid)) return -EPERM;
    }
    if ((uid!=NOID && uid!=n->uid) || (gid!=NOID && gid!=n->gid)){
        if (n->type==T_REG) n->mode&=~(S_ISUID|S_ISGID);                    /* changing the owner drops the setuid/setgid bits */
    }
    if (uid!=NOID) n->uid=uid;
    if (gid!=NOID) n->gid=gid;
    n->flags&=~IF_BOOT;
    return 0;
}

/* ---- the uid/gid system calls (i386 numbers; the *32 variants have the same signatures here since ids are 32 bit) ---- */
static int set_ids(uint32_t *r, uint32_t *e, uint32_t *s, uint32_t nr, uint32_t ne, uint32_t ns){
    if (!cred_is_root()){
        uint32_t a[3]={*r,*e,*s};
        if (nr!=NOID && nr!=a[0] && nr!=a[1] && nr!=a[2]) return -EPERM;
        if (ne!=NOID && ne!=a[0] && ne!=a[1] && ne!=a[2]) return -EPERM;
        if (ns!=NOID && ns!=a[0] && ns!=a[1] && ns!=a[2]) return -EPERM;
    }
    if (nr!=NOID) *r=nr;
    if (ne!=NOID) *e=ne;
    if (ns!=NOID) *s=ns;
    return 0;
}
int cred_sys(uint32_t n, uint32_t a, uint32_t b, uint32_t c){
    struct grp *g=current->g;
    switch (n){
    case 24: case 199: return (int)g->uid;
    case 49: case 201: return (int)g->euid;
    case 47: case 200: return (int)g->gid;
    case 50: case 202: return (int)g->egid;
    case 23: case 213:                                        /* setuid */
        if (g->euid==0) { g->uid=g->euid=g->suid=a; return 0; }
        if (a==g->uid || a==g->suid){ g->euid=a; return 0; }
        return -EPERM;
    case 46: case 214:                                        /* setgid */
        if (g->euid==0) { g->gid=g->egid=g->sgid=a; return 0; }
        if (a==g->gid || a==g->sgid){ g->egid=a; return 0; }
        return -EPERM;
    case 70: case 203: {                                      /* setreuid(ruid, euid) */
        uint32_t oldr=g->uid; int r;
        if (!cred_is_root()){
            if (a!=NOID && a!=g->uid && a!=g->euid) return -EPERM;
            if (b!=NOID && b!=g->uid && b!=g->euid && b!=g->suid) return -EPERM;
        }
        r=0; if (a!=NOID) g->uid=a; if (b!=NOID) g->euid=b;
        if (a!=NOID || (b!=NOID && b!=oldr)) g->suid=g->euid;
        return r; }
    case 71: case 204: {                                      /* setregid */
        uint32_t oldr=g->gid;
        if (!cred_is_root()){
            if (a!=NOID && a!=g->gid && a!=g->egid) return -EPERM;
            if (b!=NOID && b!=g->gid && b!=g->egid && b!=g->sgid) return -EPERM;
        }
        if (a!=NOID) g->gid=a; if (b!=NOID) g->egid=b;
        if (a!=NOID || (b!=NOID && b!=oldr)) g->sgid=g->egid;
        return 0; }
    case 164: case 208: return set_ids(&g->uid,&g->euid,&g->suid,a,b,c);        /* setresuid */
    case 170: case 210: return set_ids(&g->gid,&g->egid,&g->sgid,a,b,c);        /* setresgid */
    case 165: case 209: case 171: case 211: {                                   /* getresuid / getresgid */
        if (!uptr_ok((void*)a,4)||!uptr_ok((void*)b,4)||!uptr_ok((void*)c,4)) return -EFAULT;
        int u=(n==165||n==209);
        *(uint32_t*)a=u?g->uid:g->gid; *(uint32_t*)b=u?g->euid:g->egid; *(uint32_t*)c=u?g->suid:g->sgid; return 0; }
    case 138: case 215: return (int)g->euid;                  /* setfsuid: fsuid follows euid; returns the previous value */
    case 139: case 216: return (int)g->egid;
    case 80: case 205: {                                      /* getgroups(size, list) */
        int cnt=g->ngroups;
        if (a==0) return cnt;
        if ((int)a<cnt) return -EINVAL;
        if (cnt && !uptr_ok((void*)b,(uint32_t)cnt*4)) return -EFAULT;
        for (int i=0;i<cnt;i++) ((uint32_t*)b)[i]=g->groups[i];
        return cnt; }
    case 81: case 206: {                                      /* setgroups(size, list): root only */
        if (!cred_is_root()) return -EPERM;
        if (a>32) return -EINVAL;
        if (a && !uptr_ok((void*)b,a*4)) return -EFAULT;
        for (uint32_t i=0;i<a;i++) g->groups[i]=((uint32_t*)b)[i];
        g->ngroups=(int)a; return 0; }
    }
    return -ENOSYS;
}
