/* ATA PIO disk + persistent snapshot of the modified part of the root filesystem */
#include "kernel.h"

#define ATA_DATA 0x1F0
#define ATA_ERR 0x1F1
#define ATA_COUNT 0x1F2
#define ATA_LBA0 0x1F3
#define ATA_LBA1 0x1F4
#define ATA_LBA2 0x1F5
#define ATA_DRV 0x1F6
#define ATA_CMD 0x1F7
#define ATA_CTL 0x3F6

static int disk_ok; static uint32_t disk_sectors;

static inline void insw_(uint16_t port, void *buf, uint32_t cnt){ asm volatile("rep insw":"+D"(buf),"+c"(cnt):"d"(port):"memory"); }
static inline void outsw_(uint16_t port, const void *buf, uint32_t cnt){ asm volatile("rep outsw":"+S"(buf),"+c"(cnt):"d"(port)); }
static int ata_wait(int want_drq){
    for (int i=0;i<4000000;i++){
        uint8_t st=inb(ATA_CMD);
        if (st&0x01 || st&0x20) return -1;
        if (!(st&0x80)){ if (!want_drq || (st&0x08)) return 0; }
    }
    return -1;
}
void ata_init(void){
    outb(ATA_CTL,2);                                  /* nIEN: polling only */
    outb(ATA_DRV,0xA0); for(int i=0;i<4;i++) inb(ATA_CTL);
    if (inb(ATA_CMD)==0xFF) return;                   /* floating bus: no controller */
    outb(ATA_COUNT,0); outb(ATA_LBA0,0); outb(ATA_LBA1,0); outb(ATA_LBA2,0);
    outb(ATA_CMD,0xEC);
    if (!inb(ATA_CMD)) return;
    if (ata_wait(1)<0) return;
    uint16_t id[256]; insw_(ATA_DATA,id,256);
    disk_sectors=id[60]|((uint32_t)id[61]<<16);
    if (disk_sectors<64) return;
    disk_ok=1;
    klogf("[ata] primary master: %u MB (PIO)\n",disk_sectors/2048);
}
static int ata_rw(uint32_t lba, uint32_t n, void *buf, int write){
    uint8_t *p=buf;
    while (n){
        uint32_t c=n>128?128:n;
        outb(ATA_DRV,0xE0|((lba>>24)&0x0F)); outb(ATA_COUNT,c&0xFF);
        outb(ATA_LBA0,lba&0xFF); outb(ATA_LBA1,(lba>>8)&0xFF); outb(ATA_LBA2,(lba>>16)&0xFF);
        outb(ATA_CMD,write?0x30:0x20);
        for (uint32_t i=0;i<c;i++){
            if (ata_wait(1)<0) return -EIO;
            if (write) outsw_(ATA_DATA,p,256); else insw_(ATA_DATA,p,256);
            p+=512;
        }
        if (write){ outb(ATA_CMD,0xE7); ata_wait(0); }
        lba+=c; n-=c;
    }
    return 0;
}

/* snapshot format: sector 0 = {"NXSN", u32 bytes, u32 checksum, u32 records}; data from sector 1 (NXRD-like records) */
struct snap_ctx { uint8_t *buf; uint32_t len, cap, count; int overflow; };
static uint32_t cksum(const uint8_t *p, uint32_t n){ uint32_t a=1,b=0; for(uint32_t i=0;i<n;i++){ a=(a+p[i])%65521; b=(b+a)%65521; } return (b<<16)|a; }
static void put32(struct snap_ctx *c, uint32_t v){ if(c->len+4>c->cap){ c->overflow=1; return; } memcpy(c->buf+c->len,&v,4); c->len+=4; }
static void put_bytes(struct snap_ctx *c, const void *d, uint32_t n){
    if (c->len+((n+3)&~3u)>c->cap){ c->overflow=1; return; }
    memcpy(c->buf+c->len,d,n); memset(c->buf+c->len+n,0,((n+3)&~3u)-n); c->len+=(n+3)&~3u;
}
static void snap_cb(const char *path, struct inode *n, void *vctx){
    struct snap_ctx *c=vctx; uint32_t pl=strlen(path);
    if (!n){ put32(c,pl); put32(c,0xFFFF0000u); put32(c,0); put32(c,0); put_bytes(c,path,pl); c->count++; return; }
    uint32_t mode=n->mode&07777, sz=0;
    if (n->type==T_DIR) mode|=0x4000; else if (n->type==T_LNK){ mode|=0xA000; sz=n->size; } else { mode|=0x8000; sz=n->size; }
    put32(c,pl); put32(c,mode); put32(c,sz); put32(c,(n->uid<<16)|(n->gid&0xFFFF)); put_bytes(c,path,pl);       /* v2 record: + owner word */
    if (sz) put_bytes(c,n->data,sz);
    c->count++;
}
int snapshot_write(void){
    if (!disk_ok) return 0;
    struct snap_ctx c; c.cap=(disk_sectors-1)*512; if (c.cap>(48u<<20)) c.cap=48u<<20;
    c.buf=kmalloc(c.cap); if(!c.buf) return -ENOMEM;
    c.len=0; c.count=0; c.overflow=0;
    vfs_walk_snapshot(snap_cb,&c);
    if (c.overflow){ kfree(c.buf); klogf("[snapshot] too large for disk\n"); return -ENOSPC; }
    uint32_t sectors=(c.len+511)/512;
    memset(c.buf+c.len,0,sectors*512-c.len);
    int r=ata_rw(1,sectors,c.buf,1);
    uint8_t hdr[512]; memset(hdr,0,512); memcpy(hdr,"NXS2",4);
    *(uint32_t*)(hdr+4)=c.len; *(uint32_t*)(hdr+8)=cksum(c.buf,c.len); *(uint32_t*)(hdr+12)=c.count;
    if (r==0) r=ata_rw(0,1,hdr,1);
    klogf("[snapshot] saved %u changes (%u KB) to disk: %s\n",c.count,c.len/1024,r==0?"ok":"FAILED");
    kfree(c.buf); return r;
}
void snapshot_restore(void){
    if (!disk_ok) return;
    uint8_t hdr[512]; if (ata_rw(0,1,hdr,0)<0 || (memcmp(hdr,"NXSN",4) && memcmp(hdr,"NXS2",4))) { klogf("[snapshot] no saved state on disk\n"); return; }
    uint32_t len=*(uint32_t*)(hdr+4), sum=*(uint32_t*)(hdr+8), cnt=*(uint32_t*)(hdr+12);
    if (!len || len>(48u<<20) || len/512>disk_sectors){ return; }
    uint32_t sectors=(len+511)/512; uint8_t *buf=kmalloc(sectors*512); if(!buf) return;
    if (ata_rw(1,sectors,buf,0)<0 || cksum(buf,len)!=sum){ klogf("[snapshot] corrupt, ignored\n"); kfree(buf); return; }
    uint8_t *p=buf; uint32_t applied=0; int v2=!memcmp(hdr,"NXS2",4), hl=v2?16:12;
    for (uint32_t i=0;i<cnt && (uint32_t)(p-buf)+hl<=len;i++){
        uint32_t pl=((uint32_t*)p)[0], mode=((uint32_t*)p)[1], sz=((uint32_t*)p)[2], own=v2?((uint32_t*)p)[3]:0; p+=hl;
        char path[200]; if (pl>199) break; memcpy(path,p,pl); path[pl]=0; p+=(pl+3)&~3u;
        vfs_apply_record(path,mode,own>>16,own&0xFFFF,p,sz); p+=(sz+3)&~3u; applied++;
    }
    kfree(buf);
    klogf("[snapshot] restored %u changes from disk\n",applied);
}
