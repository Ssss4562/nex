#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>
#include <fcntl.h>
#include <time.h>
#include <errno.h>
#include <dirent.h>
#include <sys/stat.h>
#include <sys/wait.h>
#include <sys/utsname.h>

int main(int argc, char **argv, char **envp){
    printf("hello from musl on Nex! argc=%d argv0=%s\n", argc, argv[0]);
    for (char **e=envp; *e; e++) printf("env: %s\n", *e);
    printf("pid=%d ppid=%d\n", getpid(), getppid());
    struct utsname u; uname(&u); printf("uname: %s %s %s %s\n", u.sysname, u.nodename, u.release, u.machine);
    char *p=malloc(1<<20); memset(p,7,1<<20); printf("malloc 1MB ok %d\n", p[12345]);
    char *q=realloc(p, 4<<20); printf("realloc ok %d\n", q[12345]); free(q);
    time_t t=time(NULL); printf("time=%ld %s", (long)t, ctime(&t));
    int fd=open("/etc/hostname",O_RDONLY); char b[64]={0}; int n=read(fd,b,63); close(fd); printf("hostname(%d)=%s", n, b);
    struct stat st; if (stat("/bin/sh",&st)==0) printf("stat /bin/sh size=%ld mode=%o\n",(long)st.st_size,st.st_mode);
    DIR *d=opendir("/etc"); struct dirent *de; printf("/etc:"); while((de=readdir(d))) printf(" %s",de->d_name); printf("\n"); closedir(d);
    int pid=fork();
    if (pid==0){ printf("child running\n"); _exit(7); }
    int status; waitpid(pid,&status,0); printf("child exit=%d\n", WEXITSTATUS(status));
    int pp[2]; pipe(pp); if (fork()==0){ write(pp[1],"via pipe",8); _exit(0); } close(pp[1]); n=read(pp[0],b,63); b[n]=0; printf("pipe: %s\n", b); wait(NULL);
    struct timespec ts={0,100000000}; nanosleep(&ts,NULL); printf("slept\n");
    char cwd[128]; getcwd(cwd,128); printf("cwd=%s\n",cwd);
    printf("done\n");
    return 0;
}
