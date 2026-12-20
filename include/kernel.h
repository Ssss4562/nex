#pragma once
#include "generated/autoconf.h"
#include <stdint.h>
#include <stddef.h>
#include <stdarg.h>

#define PAGE_SIZE 4096
#define USER_BASE 0x40000000u
#define USER_TOP  0xC0000000u
#define USER_STACK_TOP 0xB0000000u
#define USER_FB_BASE 0xA0000000u

/* errno */
#define EPERM 1
#define ENOENT 2
#define ESRCH 3
#define EINTR 4
#define EIO 5
#define ENOEXEC 8
#define EBADF 9
#define ECHILD 10
#define ENOMEM 12
#define EFAULT 14
#define EEXIST 17
#define ENOTDIR 20
#define EISDIR 21
#define EINVAL 22
#define EMFILE 24
#define ENOTTY 25
#define ENOSPC 28
#define EPIPE 32
#define ENOSYS 38
#define ETIMEDOUT 110
#define ENOTEMPTY 39
#define ENXIO 6
#define E2BIG 7
#define EAGAIN 11
#define EACCES 13
#define ESPIPE 29
#define ERANGE 34
#define ENAMETOOLONG 36
#define ELOOP 40
#define ENOTSOCK 88
#define EAFNOSUPPORT 97
#define EADDRINUSE 98
#define EISCONN 106
#define ENOTCONN 107
#define ECONNREFUSED 111
#define ENODEV 19

/* io */
static inline void outb(uint16_t p, uint8_t v){ asm volatile("outb %0,%1"::"a"(v),"Nd"(p)); }
static inline uint8_t inb(uint16_t p){ uint8_t r; asm volatile("inb %1,%0":"=a"(r):"Nd"(p)); return r; }
static inline void outw(uint16_t p, uint16_t v){ asm volatile("outw %0,%1"::"a"(v),"Nd"(p)); }
static inline uint16_t inw(uint16_t p){ uint16_t r; asm volatile("inw %1,%0":"=a"(r):"Nd"(p)); return r; }
static inline void outl(uint16_t p, uint32_t v){ asm volatile("outl %0,%1"::"a"(v),"Nd"(p)); }
static inline uint32_t inl(uint16_t p){ uint32_t r; asm volatile("inl %1,%0":"=a"(r):"Nd"(p)); return r; }
static inline uint32_t irq_save(void){ uint32_t f; asm volatile("pushf; pop %0; cli":"=r"(f)::"memory"); return f; }
static inline void irq_restore(uint32_t f){ asm volatile("push %0; popf"::"r"(f):"memory","cc"); }

struct regs {
    uint32_t gs, fs, es, ds;
    uint32_t edi, esi, ebp, esp_dummy, ebx, edx, ecx, eax;
    uint32_t int_no, err;
    uint32_t eip, cs, eflags, useresp, ss;
};

/* lib */
void *memcpy(void *d, const void *s, size_t n);
void *memset(void *d, int c, size_t n);
void *memmove(void *d, const void *s, size_t n);
int memcmp(const void *a, const void *b, size_t n);
size_t strlen(const char *s);
int strcmp(const char *a, const char *b);
int strncmp(const char *a, const char *b, size_t n);
char *strcpy(char *d, const char *s);
char *strcat(char *d, const char *s);
char *strncpy(char *d, const char *s, size_t n);
char *strchr(const char *s, int c);
char *strrchr(const char *s, int c);
int kvsnprintf(char *buf, size_t n, const char *fmt, va_list ap);
int ksnprintf(char *buf, size_t n, const char *fmt, ...);
void kprintf(const char *fmt, ...);
void klog_put(char c);
int klog_read(char *buf, int max);
void panic(const char *msg) __attribute__((noreturn));
void panicf(const char *fmt, ...) __attribute__((noreturn));
void panic_regs(const char *msg, struct regs *r) __attribute__((noreturn));
int kernel_panicking(void);
void sysrq_trigger(char k);
#define BUG() panicf("BUG at %s:%d (%s)",__FILE__,__LINE__,__func__)
#define BUG_ON(c) do { if (c) BUG(); } while (0)

/* memory */
void pmm_init(uint32_t mem_top);
void pmm_reserve(uint32_t a, uint32_t b);
uint32_t pmm_alloc(void);
void pmm_free(uint32_t pa);
uint32_t pmm_alloc_user(void);
void phys_read(uint32_t pa, void *dst, uint32_t n);
void phys_write(uint32_t pa, const void *src, uint32_t n);
void *vmm_ioremap_dyn(uint32_t phys, uint32_t len);
void vmm_user_pages(uint32_t *pd, uint32_t *pages);
extern uint32_t avenrun[3]; void loadavg_tick(void); extern uint32_t ctxt_switches;
extern uint32_t vmm_id_top;
void acpi_init(void); void acpi_poweroff(void); void acpi_reboot(void); void acpi_tick(void);
uint32_t pmm_free_count(void);
uint32_t pmm_total_count(void);
uint32_t pmm_alloc_range(uint32_t npages);
void heap_init(uint32_t base, uint32_t size);
void *kmalloc(size_t n);
void *kzalloc(size_t n);
void kfree(void *p);
void *krealloc(void *p, size_t n);
uint32_t heap_used(void);
uint32_t heap_size(void);

#define PTE_P 1
#define PTE_W 2
#define PTE_U 4
#define PTE_NOFREE 0x200
void vmm_init(uint32_t ram_top, uint32_t fb_phys);
extern uint32_t *kernel_pd;
uint32_t *vmm_new_pd(void);
int vmm_map(uint32_t *pd, uint32_t va, uint32_t pa, uint32_t flags);
uint32_t vmm_phys(uint32_t *pd, uint32_t va);
void vmm_free(uint32_t *pd);
uint32_t *vmm_clone(uint32_t *src);
int vmm_alloc_range(uint32_t *pd, uint32_t va, uint32_t len);
int copy_to_pd(uint32_t *pd, uint32_t va, const void *src, uint32_t len);
static inline void load_cr3(uint32_t pa){ asm volatile("mov %0,%%cr3"::"r"(pa):"memory"); }

/* cpu */
void gdt_init(void);
void tss_set_stack(uint32_t esp0);
void idt_init(void);
void irq_install(int irq, void (*fn)(struct regs *));
void pit_init(int hz);
extern volatile uint32_t ticks;
uint32_t rtc_unix_time(void);

/* devices */
void serial_init(void);
void serial_putc(char c);
int serial_poll_rx(void);
void console_init(void);
void console_putc(char c);
void console_write(const char *s, size_t n);
void console_set_graphics(int on);
int console_graphics(void);
void console_redraw(void);
struct fbinfo { uint32_t phys, width, height, pitch, bpp; };
int fb_init(uint32_t addr, uint32_t pitch, uint32_t w, uint32_t h, uint32_t bpp);
void console_nl(int crlf);
void fb_disable(void);
void nic_mmio_hints(void);
void console_size(int *r,int *c,int *w,int *h);
extern struct fbinfo fbi;
int gpu_present(void); uint32_t gpu_vram(void); uint32_t gpu_virtual_height(void); uint32_t gpu_yoffset(void);
int gpu_set_mode(uint32_t w, uint32_t h, uint32_t vh); int gpu_pan(uint32_t y); void gpu_init(const char *cmdline);
void console_mode_changed(void);
void vt_putc(int idx, char c); void vt_write(int idx, const char *s, size_t n);
void console_vt_switch(int n); int console_active_vt(void); void console_scroll_view(int delta); int console_view_page(void);
void cmdline_init(const char *boot); const char *cmdline_all(void); int cmdline_has(const char *opt); int cmdline_get(const char *key, char *out, int n); long cmdline_int(const char *key, long def);
void cmdline_init_args(char *store, int storesz, char **argv, int *argc, int argmax, char **envp, int *envc, int envmax);
extern int klog_quiet;
#define PCI_MAX 96
struct pcidev { uint8_t bus,dev,fn,hdr,irq; uint16_t vid,did; uint32_t cls; uint32_t bar[6]; };
extern struct pcidev pci_devs[PCI_MAX]; extern int pci_ndevs;
uint32_t pci_read(int b,int d,int f,int o);
void pci_write(int b,int d,int f,int o,uint32_t v);
void pci_probe(void);
uint32_t pci_find(uint8_t cls, uint8_t sub, uint32_t *bar0);
void pci_scan(void);
void klogf(const char *fmt, ...);
extern uint32_t klog_total; uint32_t klog_oldest(void);
int klog_tail(uint32_t *pos, char *buf, int max);
void klogdev_init(void);
extern uint32_t vmm_mmio_hint[16];
extern uint32_t vmm_ram_hint[8];
extern uint32_t fb_pte_flags;
void *ioremap(uint32_t phys);
void console_owner_exit(int pid);
/* NIC drivers (kernel/nic.c) */
int nic_probe(uint8_t mac[6], int *irq, const char **name);
int nic_tx(const uint8_t *f, int len);
void nic_rx_poll(void (*cb)(const uint8_t*,int));
void nic_irq_ack(void);
int nic_present(void);
void kbd_event(uint8_t code, int e, int press);
void evq_push(uint32_t type, uint32_t code, int32_t value);
void usb_start(void);
void sched_dump(void);
extern int lapic_mode;
void lapic_early(void);
int lapic_present(void);
int irq0_alive(int total_ms);
int lapic_timer_start(int hz);
void lapic_eoi(void);
void keyboard_init(void);
void mouse_init(void);
void tty_input(char c);

/* input events */
struct input_event { uint32_t type, code; int32_t value; };
void evq_push(uint32_t type, uint32_t code, int32_t value);
extern int evq_open_count;
void kbd_set_gfx(int on);

/* vfs */
#define T_REG 1
#define T_DIR 2
#define T_DEV 3
#define T_SOCK 4
#define T_LNK 5
#define O_RDONLY 0
#define O_WRONLY 1
#define O_RDWR 2
#define O_CREAT 0x40
#define O_TRUNC 0x200
#define O_APPEND 0x400
#define O_NONBLOCK 0x800
#define POLLIN 1
#define POLLOUT 4
#define POLLHUP 0x10
struct file;
struct fops {
    int (*read)(struct file *, void *, size_t);
    int (*write)(struct file *, const void *, size_t);
    int (*ioctl)(struct file *, uint32_t, uint32_t);
    int (*poll)(struct file *);
    void (*close)(struct file *);
};
struct inode {
    int type; char name[32]; uint32_t mode; uint32_t uid, gid;
    struct inode *parent, *child, *next;
    uint8_t *data; uint32_t size, cap, mtime; int nopen, unlinked; uint8_t flags;
    const struct fops *ops; void *priv;
};
struct file { struct inode *ino; uint32_t pos; int flags; int ref; const struct fops *ops; void *priv; };
struct nx_stat { uint32_t mode, type, size, mtime; };
#define S_ISUID 04000
#define S_ISGID 02000
#define S_ISVTX 01000
#define S_IFMT 0170000
#define S_IFREG 0100000
#define S_IFDIR 0040000
#define S_IFCHR 0020000
#define S_IFLNK 0120000
#define S_IFSOCK 0140000
#define S_IFIFO 0010000
struct nx_dirent { uint32_t type; char name[60]; };
void vfs_init(void);
#define IF_BOOT 1
int snapshot_write(void);
void snapshot_restore(void);
void ata_init(void);
void vfs_record_whiteout(struct inode *n);
void vfs_walk_snapshot(void (*cb)(const char *path, struct inode *n, void *ctx), void *ctx);
int vfs_apply_record(const char *path, uint32_t mode, uint32_t uid, uint32_t gid, const uint8_t *data, uint32_t sz);
int vfs_getdents64(struct file *f, uint8_t *buf, int bytes);
void vfs_fill_stat64(struct inode *n, uint8_t *o);
int vfs_truncate(struct inode *i, uint32_t len);

struct inode *vfs_lookup(const char *path, struct inode *cwd);
struct inode *vfs_create(const char *path, struct inode *cwd, int type, uint32_t mode);
struct inode *vfs_mkdev(const char *path, const struct fops *ops, void *priv);
int vfs_open(const char *path, int flags, struct file **out);
void file_get(struct file *f);
void file_put(struct file *f);
int file_read(struct file *f, void *b, size_t n);
int file_write(struct file *f, const void *b, size_t n);
int file_poll(struct file *f);
int vfs_unlink(const char *path);
int vfs_rename(const char *a, const char *b);
int vfs_link(const char *oldpath, const char *newpath, struct inode *cwd);
int vfs_getcwd(struct inode *cwd, char *buf, int n);
int vfs_write_file(const char *path, const void *data, size_t n);
struct file *file_alloc(void);
int pipe_create(struct file **r, struct file **w);
int sock_socket(int dom, int type, int proto, struct file **out);
int sock_pair(struct file **a, struct file **b);
int sock_is_unix(struct file *f);
int net_socket(int dom, int type, int proto, struct file **out);
int sock_name(struct file *f, char *buf, int n);
int sock_bind(struct file *f, const char *path);
int sock_listen(struct file *f);
int sock_accept(struct file *f, struct file **out);
int sock_connect(struct file *f, const char *path);
void initrd_load(uint32_t start, uint32_t end);
extern struct file *tty_file_template;

/* sched */
#define NTASK 128
#define NOFILE 64
#define KSTACK CONFIG_KSTACK_SIZE   /* the TCP send path alone keeps ~6 KB of frame buffers on the stack (see Kconfig) */
enum { T_UNUSED, T_RUN, T_SLEEP, T_ZOMBIE };
struct sigact { uint32_t handler, flags, restorer, mask[2]; };
/* State shared by every thread of one process (CLONE_THREAD). A plain fork() gets a private copy. */
struct grp {
    struct file *fds[NOFILE]; uint64_t cloexec; struct inode *cwd;
    uint32_t umask, brk, brk_start, mmap_top;
    struct sigact sa[33];
    uint32_t uid, euid, suid, gid, egid, sgid; int ngroups; uint32_t groups[32];   /* credentials: shared by all threads of a process */
    int nthr;            /* live threads (tasks not yet finished) */
    int exiting;         /* exit_group / fatal signal in progress */
    int gexit;           /* wait()-style status the process ends with */
    struct task *leader; /* the thread whose pid is the process id */
};
struct task {
    int pid, ppid, state; uint32_t esp; uint8_t *kstack; uint32_t *pd;
    struct grp *g; int tgid;   /* pid = thread id (unique); tgid = process id (== leader's pid) */
    char name[16];
    int exit_code; void *wchan; uint32_t wake_tick; int killed, kill_sig;
    uint32_t start_tick, cpu_ticks; int pgid, sid, ctty;      /* ctty: 1+index of the controlling pty, 0 = console */
    uint32_t tls_base, alarm_tick, alarm_int;
    uint32_t sigpend, sigmask;
    uint32_t clear_tid;                    /* CLONE_CHILD_CLEARTID / set_tid_address: zeroed + futex-woken at thread exit */
    uint32_t fut_addr, fut_bits; int fut_woken;   /* futex wait state (fut_addr != 0 while waiting) */
};
extern struct task *current;
extern struct task *tasks[NTASK];
extern int poll_chan;
void sched_init(void);
void schedule(void);
void sleep_on(void *chan);
void wakeup(void *chan);
int task_kthread(void (*fn)(void), const char *name);
int do_fork(struct regs *r);
int do_clone(struct regs *r, uint32_t flags, uint32_t newsp, uint32_t ptid, uint32_t tls, uint32_t ctid);
void do_thread_exit(int code) __attribute__((noreturn));
int do_futex(uint32_t uaddr, int op, uint32_t val, uint32_t timeout, uint32_t uaddr2, uint32_t val3);
int futex_wake_addr(uint32_t *pd, uint32_t addr, int count, uint32_t bits);
int do_futex64(uint32_t uaddr, int op, uint32_t val, uint32_t timeout, uint32_t uaddr2, uint32_t val3, int ts64);
int do_tgkill(int tgid, int tid, int sig);
int sys_epoll_create(int flags);
int sys_epoll_ctl(int epfd, int op, int fd, uint32_t uev);
int sys_epoll_wait(int epfd, uint32_t uevents, int max, int timeout_ms, int have_mask, uint32_t umask);
int sys_eventfd(uint32_t init, int flags);
/* credentials and permissions (cred.c) */
int cred_sys(uint32_t n, uint32_t a, uint32_t b, uint32_t c);
int cred_is_root(void);
int cred_in_group(uint32_t gid);
int vfs_access(const struct inode *n, int want);          /* want: 4 read, 2 write, 1 execute; 0 or -EACCES (uses the effective ids) */
int vfs_access_real(const struct inode *n, int want);     /* same with the real ids (access(2)) */
int vfs_chown(struct inode *n, uint32_t uid, uint32_t gid);
int vfs_chmod(struct inode *n, uint32_t mode);
int cred_can_signal(struct task *t);
int vfs_sticky_ok(const struct inode *dir, const struct inode *victim);
struct task *task_leader(int pid);
void do_exit(int code) __attribute__((noreturn));
void do_exit_sig(int sig) __attribute__((noreturn));
void do_exit_status(int status) __attribute__((noreturn));
int do_waitpid(int pid, int *status, int opts);
int do_kill_sig(int pid, int sig);
void send_sig(struct task *t, int sig);
void signal_deliver(struct regs *r);
int sys_sigreturn(struct regs *r);
static inline int sig_pending(struct task *t){ return t->killed || (t->sigpend & ~t->sigmask); }
void gdt_set_tls(uint32_t base);
extern uint32_t boot_time;
static inline uint32_t unix_now(void){ return boot_time + ticks/100; }
void proc_refresh(void);
void proc_init(void);
int vfs_open_at(struct inode *cwd, const char *path, int flags, int mode, struct file **out);
int vfs_symlink(const char *target, const char *path, struct inode *cwd);
int vfs_readlink(const char *path, struct inode *cwd, char *buf, int n);
struct inode *vfs_lookup_nofollow(const char *path, struct inode *cwd);
int vfs_getcwd_path(struct inode *ino, char *buf, int n);
struct task *task_find(int pid);
void kill_pgrp(int pgrp, int sig);
int tty_get_fg(void);
void tty_set_fg(int pgrp);
int do_execve(const char *path, char **argv, char **envp, struct regs *r);
int do_kill(int pid);
int fd_alloc(struct file *f);
void user_mode_jump(uint32_t eip, uint32_t esp) __attribute__((noreturn));
int elf_load(const char *path, uint32_t **pd_out, uint32_t *entry, uint32_t *brk);

/* syscalls */
void syscall_dispatch(struct regs *r);
int uptr_ok(const void *p, uint32_t len);
