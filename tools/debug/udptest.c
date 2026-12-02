#include <sys/socket.h>
#include <netinet/in.h>
#include <arpa/inet.h>
#include <poll.h>
#include <stdio.h>
#include <string.h>
#include <errno.h>
#include <unistd.h>
int main(void){
    int fd=socket(AF_INET,SOCK_DGRAM|SOCK_CLOEXEC|SOCK_NONBLOCK,0); printf("socket=%d\n",fd);
    struct sockaddr_in a; memset(&a,0,sizeof a); a.sin_family=AF_INET;
    int r=bind(fd,(void*)&a,sizeof a); printf("bind=%d\n",r);
    int one=1; r=setsockopt(fd,SOL_IP,IP_RECVERR,&one,sizeof one); printf("setsockopt RECVERR=%d errno=%d\n",r,errno);
    struct sockaddr_in ns; memset(&ns,0,sizeof ns); ns.sin_family=AF_INET; ns.sin_port=htons(53); inet_pton(AF_INET,"10.0.2.2",&ns.sin_addr);
    unsigned char q[]={0x12,0x34,1,0,0,1,0,0,0,0,0,0,3,'f','o','o',4,'t','e','s','t',0,0,1,0,1};
    r=sendto(fd,q,sizeof q,MSG_NOSIGNAL,(void*)&ns,sizeof ns); printf("sendto=%d\n",r);
    struct pollfd p={fd,POLLIN,0}; r=poll(&p,1,3000); printf("poll=%d revents=%x\n",r,p.revents);
    unsigned char buf[512]; struct sockaddr_in sa; socklen_t sl=sizeof sa;
    r=recvfrom(fd,buf,sizeof buf,0,(void*)&sa,&sl); printf("recvfrom=%d errno=%d sl=%d fam=%d port=%d addr=%08x\n",r,errno,(int)sl,sa.sin_family,ntohs(sa.sin_port),ntohl(sa.sin_addr.s_addr));
    sl=sizeof sa; r=recvfrom(fd,buf,sizeof buf,0,(void*)&sa,&sl); printf("recvfrom#2=%d errno=%d (EAGAIN=%d)\n",r,errno,EAGAIN);
    return 0;
}
