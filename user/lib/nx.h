#pragma once
#include <stdint.h>
#include <stddef.h>
#include <stdarg.h>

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
#define T_REG 1
#define T_DIR 2
#define T_DEV 3
#define T_SOCK 4
#define TTY_ECHO 1
#define TTY_ICANON 2
#define TTY_ISIG 4

struct nx_stat { uint32_t mode, type, size, mtime; };
struct nx_dirent { uint32_t type; char name[60]; };
struct pollfd { int fd; short events, revents; };
struct psinfo { int pid, ppid, state; uint32_t ticks; char name[16]; };
struct meminfo { uint32_t total_pages, free_pages, heap_used, heap_size, ticks, ntasks; };
struct fbinfo { uint32_t phys, width, height, pitch, bpp; };
struct input_event { uint32_t type, code; int32_t value; };

static inline int sc(int n, int a, int b, int c, int d, int e){
    int r; asm volatile("int $0x80":"=a"(r):"a"(n),"b"(a),"c"(b),"d"(c),"S"(d),"D"(e):"memory"); return r;
}
#define S0(n) sc(n,0,0,0,0,0)
#define S1(n,a) sc(n,(int)(a),0,0,0,0)
#define S2(n,a,b) sc(n,(int)(a),(int)(b),0,0,0)
#define S3(n,a,b,c) sc(n,(int)(a),(int)(b),(int)(c),0,0)

void exit(int c) __attribute__((noreturn));
static inline int fork(void){ return S0(2); }
static inline int read(int fd, void *b, int n){ return S3(3,fd,b,n); }
static inline int write(int fd, const void *b, int n){ return S3(4,fd,b,n); }
static inline int open(const char *p, int f){ return S3(5,p,f,0); }
static inline int close(int fd){ return S1(6,fd); }
static inline int waitpid(int pid, int *st){ return S3(7,pid,st,0); }
static inline int waitpid_nb(int pid, int *st){ return S3(7,pid,st,1); }
static inline int set_nonblock(int fd){ return S3(221,fd,4,0x800); }
static inline int unlink(const char *p){ return S1(10,p); }
static inline int execve(const char *p, char **argv){ return S3(11,p,argv,0); }
static inline int execve_env(const char *p, char **argv, char **envp){ return S3(11,p,argv,envp); }
static inline int chdir(const char *p){ return S1(12,p); }
static inline int time(void){ return S0(13); }
static inline int lseek(int fd, int off, int wh){ return S3(19,fd,off,wh); }
static inline int getpid(void){ return S0(20); }
static inline int kill(int pid){ return S2(37,pid,9); }
static inline int rename(const char *a, const char *b){ return S2(38,a,b); }
static inline int mkdir(const char *p){ return S2(39,p,0755); }
static inline int rmdir(const char *p){ return S1(40,p); }
static inline int dup(int fd){ return S1(41,fd); }
static inline int pipe(int fds[2]){ return S1(42,fds); }
static inline void *sbrk_raw(uint32_t a){ return (void*)S1(45,a); }
static inline int ioctl(int fd, int c, int a){ return S3(54,fd,c,a); }
static inline int dup2(int a, int b){ return S2(63,a,b); }
static inline int getppid(void){ return S0(64); }
static inline int sys_reboot(int c){ return sc(88,(int)0xfee1dead,0x28121969,c==1?0x01234567:0x4321FEDC,0,0); }
static inline int klog(char *b, int n){ return S3(103,3,b,n); }
int stat(const char *p, struct nx_stat *s);
int fstat(int fd, struct nx_stat *s);
int getdents(int fd, struct nx_dirent *d, int bytes);
static inline int setpgid(int pid, int pg){ return S2(57,pid,pg); }
static inline int setsid(void){ return S0(66); }
static inline int wexit(int st){ return (st&0x7f) ? 128+(st&0x7f) : (st>>8)&0xff; }
static inline int poll(struct pollfd *f, int n, int ms){ return S3(168,f,n,ms); }
static inline int getcwd(char *b, int n){ return S2(183,b,n); }
int msleep(int ms);
int ticks(void);
static inline int psinfo(struct psinfo *p, int n){ return S2(1002,p,n); }
static inline int meminfo(struct meminfo *m){ return S1(1003,m); }
static inline int yield(void){ return S0(158); }
int usocket(void);
int ubind(int fd, const char *p);
int ulisten(int fd);
int uaccept(int fd);
int uconnect(int fd, const char *p);
static inline void *fb_map(struct fbinfo *i){ return (void*)S1(1030,i); }

/* libc-lite */
size_t strlen(const char *s);
int strcmp(const char *a, const char *b);
int strncmp(const char *a, const char *b, size_t n);
char *strcpy(char *d, const char *s);
char *strncpy(char *d, const char *s, size_t n);
char *strcat(char *d, const char *s);
char *strchr(const char *s, int c);
char *strrchr(const char *s, int c);
char *strstr(const char *h, const char *n);
void *memcpy(void *d, const void *s, size_t n);
void *memset(void *d, int c, size_t n);
void *memmove(void *d, const void *s, size_t n);
int memcmp(const void *a, const void *b, size_t n);
void *malloc(size_t n);
void *calloc(size_t n, size_t m);
void *realloc(void *p, size_t n);
void free(void *p);
int atoi(const char *s);
int vsnprintf(char *b, size_t n, const char *f, va_list ap);
int snprintf(char *b, size_t n, const char *f, ...);
int printf(const char *f, ...);
int fprintf(int fd, const char *f, ...);
int puts(const char *s);
int putchar(int c);
int isatty(int fd);
int tty_flags(int fd);
void tty_setflags(int fd, int f);
int readline_fd(int fd, char *buf, int max);
static inline int isdigit(int c){ return c>='0'&&c<='9'; }
static inline int isspace(int c){ return c==' '||c=='\t'||c=='\n'||c=='\r'; }
static inline int isalpha(int c){ return (c>='a'&&c<='z')||(c>='A'&&c<='Z'); }
static inline int tolower(int c){ return (c>='A'&&c<='Z')?c+32:c; }
