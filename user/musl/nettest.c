#include <stdio.h>
#include <string.h>
#include <unistd.h>
#include <errno.h>
#include <sys/socket.h>
#include <sys/wait.h>
#include <netinet/in.h>
#include <arpa/inet.h>
#include <poll.h>

int main(void){
    int ls=socket(AF_INET,SOCK_STREAM,0); printf("socket=%d\n",ls);
    struct sockaddr_in a={0}; a.sin_family=AF_INET; a.sin_port=htons(5001); a.sin_addr.s_addr=htonl(INADDR_ANY);
    printf("bind=%d\n",bind(ls,(void*)&a,sizeof a)); printf("listen=%d\n",listen(ls,4));
    if (fork()==0){
        struct sockaddr_in pa; socklen_t pl=sizeof pa; int c=accept(ls,(void*)&pa,&pl); printf("[srv] accept=%d from %s:%d\n",c,inet_ntoa(pa.sin_addr),ntohs(pa.sin_port));
        char b[100]; int n=read(c,b,99); printf("[srv] read=%d\n",n); if(n>0){ b[n]=0; printf("[srv] got '%s'\n",b); write(c,"pong",4); } close(c); _exit(0);
    }
    close(ls);
    int s=socket(AF_INET,SOCK_STREAM,0); struct sockaddr_in d={0}; d.sin_family=AF_INET; d.sin_port=htons(5001); inet_aton("127.0.0.1",&d.sin_addr);
    int r=connect(s,(void*)&d,sizeof d); printf("[cli] connect=%d errno=%d\n",r,errno);
    r=write(s,"ping",4); printf("[cli] write=%d\n",r);
    char b[100]; r=read(s,b,99); printf("[cli] read=%d\n",r); if(r>0){ b[r]=0; printf("[cli] got '%s'\n",b); }
    close(s); wait(NULL);
    /* UDP */
    int u=socket(AF_INET,SOCK_DGRAM,0); struct sockaddr_in ua={0}; ua.sin_family=AF_INET; ua.sin_port=htons(5002); bind(u,(void*)&ua,sizeof ua);
    int u2=socket(AF_INET,SOCK_DGRAM,0); inet_aton("127.0.0.1",&ua.sin_addr);
    sendto(u2,"udp!",4,0,(void*)&ua,sizeof ua); struct pollfd pf={u,POLLIN,0}; printf("poll=%d\n",poll(&pf,1,1000));
    r=recv(u,b,99,0); printf("udp recv=%d\n",r);
    return 0;
}
