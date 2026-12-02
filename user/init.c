#include "nx.h"
int main(int argc, char **argv){
    int fd=open("/etc/motd",O_RDONLY);
    if (fd>=0){ char b[1024]; int n; while((n=read(fd,b,sizeof b))>0) write(1,b,n); close(fd); }
    for (;;){
        int pid=fork();
        if (pid==0){ char *a[]={"/bin/sh","-l",NULL}; execve("/bin/sh",a); printf("init: cannot exec /bin/sh\n"); exit(1); }
        if (pid<0){ printf("init: fork failed\n"); msleep(1000); continue; }
        int st;
        for (;;){ int r=waitpid(-1,&st); if (r==pid) break; if (r<0){ msleep(100); break; } }
        printf("\n[init] shell exited, restarting\n");
    }
}
