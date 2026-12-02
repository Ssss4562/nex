/* pseudo-terminal test: run an interactive shell on a pty, feed it commands, print what comes back */
#define _GNU_SOURCE
#include <stdlib.h>
#include <stdio.h>
#include <fcntl.h>
#include <unistd.h>
#include <string.h>
#include <poll.h>
#include <sys/ioctl.h>
#include <sys/wait.h>
int main(void){
    int m=posix_openpt(O_RDWR|O_NOCTTY); if (m<0){ perror("posix_openpt"); return 1; }
    if (grantpt(m)||unlockpt(m)){ perror("grantpt/unlockpt"); return 1; }
    char *sn=ptsname(m); printf("slave: %s\n",sn?sn:"(null)");
    int pid=fork();
    if (pid==0){
        setsid(); int s=open(sn,O_RDWR); if (s<0){ perror("open slave"); _exit(1); }
        ioctl(s,TIOCSCTTY,0); dup2(s,0); dup2(s,1); dup2(s,2); if (s>2) close(s); close(m);
        execl("/bin/sh","sh","-i",(char*)0); _exit(127);
    }
    const char *cmds="echo hello-from-pty\nuname -s\nexit\n";
    usleep(500000); write(m,cmds,strlen(cmds));
    char b[256]; int n, total=0;
    for (;;){ struct pollfd p={m,POLLIN,0}; int r=poll(&p,1,4000); if (r<=0) break; n=read(m,b,sizeof b-1); if (n<=0) break; b[n]=0; fputs(b,stdout); total+=n; }
    printf("\n[pttest] %d bytes from the pty\n",total);
    int st; waitpid(pid,&st,0); printf("[pttest] shell exit status %d\n",WEXITSTATUS(st));
    return 0;
}
