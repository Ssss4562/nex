/* nex init (PID 1): runs OpenRC runlevels, respawns the console shell, handles shutdown */
#define _GNU_SOURCE
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>
#include <fcntl.h>
#include <errno.h>
#include <signal.h>
#include <sys/wait.h>
#include <sys/mount.h>
#include <sys/reboot.h>
#include <sys/stat.h>
#include <sys/ioctl.h>

static volatile int want_action;   /* 0 none, 1 reboot, 2 halt, 3 poweroff */
static void on_term(int s){ want_action=1; }
static void on_usr1(int s){ want_action=2; }
static void on_usr2(int s){ want_action=3; }

static char *envp[]={"PATH=/bin:/sbin:/usr/bin:/usr/sbin","HOME=/root","TERM=linux","USER=root","SHELL=/bin/sh","LANG=C",NULL};

static int run(const char *path, const char *a1){
    pid_t p=fork();
    if (p==0){ char *av[]={(char*)path,(char*)a1,NULL}; execve(path,av,envp); _exit(127); }
    if (p<0) return -1;
    int st; while (waitpid(p,&st,0)<0 && errno==EINTR);
    return WIFEXITED(st)?WEXITSTATUS(st):128;
}
static pid_t spawn_shell(void){
    pid_t p=fork();
    if (p==0){
        setsid();
        int fd=open("/dev/console",O_RDWR); if (fd<0) _exit(1);
        dup2(fd,0); dup2(fd,1); dup2(fd,2); if (fd>2) close(fd);
        char *av[]={"/bin/sh","-l",NULL};
        execve("/bin/sh",av,envp); _exit(127);
    }
    return p;
}
/* login prompts on the other virtual terminals (Alt+F2..Alt+F4); tty1 is the root shell */
#define NGETTY 3
static pid_t getty_pid[NGETTY]; static const char *getty_tty[NGETTY]={"tty2","tty3","tty4"};
static const char *getty_path(void){ return access("/sbin/getty",X_OK)==0?"/sbin/getty":(access("/bin/getty",X_OK)==0?"/bin/getty":NULL); }
static pid_t spawn_getty(int i){
    const char *g=getty_path(); if (!g) return -1;
    pid_t p=fork();
    if (p==0){
        char *av[]={(char*)g,"38400",(char*)getty_tty[i],NULL};
        execve(g,av,envp); _exit(127);
    }
    return p;
}
static void shutdown_system(int act){
    printf("\n * Nex is shutting down...\n"); fflush(stdout);
    if (access("/sbin/openrc",X_OK)==0) run("/sbin/openrc","shutdown");
    kill(-1,SIGTERM); sleep(1); kill(-1,SIGKILL);
    sync();
    reboot(act==1?RB_AUTOBOOT: act==2?RB_HALT_SYSTEM:RB_POWER_OFF);
    for(;;) pause();
}
int main(void){
    struct sigaction sa; memset(&sa,0,sizeof sa);
    sa.sa_handler=on_term; sigaction(SIGTERM,&sa,NULL);
    sa.sa_handler=on_usr1; sigaction(SIGUSR1,&sa,NULL);
    sa.sa_handler=on_usr2; sigaction(SIGUSR2,&sa,NULL);
    signal(SIGINT,SIG_IGN); signal(SIGHUP,SIG_IGN);
    umask(022);
    mount("proc","/proc","proc",0,NULL);
    mount("tmpfs","/run","tmpfs",0,NULL);
    int fd=open("/etc/motd",O_RDONLY);
    if (fd>=0){ char b[1024]; int n; while ((n=read(fd,b,sizeof b))>0) write(1,b,n); close(fd); }
    if (access("/sbin/openrc",X_OK)==0){
        printf(" * Starting OpenRC (sysinit, boot, default)\n"); fflush(stdout);
        run("/sbin/openrc","sysinit"); run("/sbin/openrc","boot"); run("/sbin/openrc","default");
    }
    pid_t sh=spawn_shell();
    for (int i=0;i<NGETTY;i++) getty_pid[i]=spawn_getty(i);
    for (;;){
        if (want_action) shutdown_system(want_action);
        int st; pid_t p=waitpid(-1,&st,0);
        if (p<0){ if (errno==EINTR) continue; if (errno==ECHILD){ sh=spawn_shell(); sleep(1); } continue; }
        if (p==sh){ printf("\n[init] shell exited, restarting\n"); fflush(stdout); sh=spawn_shell(); }
        for (int i=0;i<NGETTY;i++) if (p==getty_pid[i]){ sleep(1); getty_pid[i]=spawn_getty(i); }     /* a login terminal ended: show a new prompt */
    }
}
