#include <sys/socket.h>
#include <netinet/in.h>
#include <arpa/inet.h>
#include <unistd.h>
#include <stdio.h>
#include <string.h>
#include <errno.h>
#include <stdint.h>
/* run as root and as a normal user: prints what the socket API allows */
static unsigned short ck(unsigned char *b,int n){ unsigned s=0; for(int i=0;i+1<n;i+=2) s+=(b[i]<<8)|b[i+1]; while(s>>16) s=(s&0xffff)+(s>>16); return ~s; }
int main(void){
  int root=(geteuid()==0); printf("euid=%d\n",(int)geteuid());
  int r=socket(AF_INET,SOCK_RAW,IPPROTO_ICMP); printf("raw socket: %s\n", r>=0?"allowed":strerror(errno)); if(r>=0) close(r);
  int s=socket(AF_INET,SOCK_STREAM,0); struct sockaddr_in a={0}; a.sin_family=AF_INET; a.sin_port=htons(80); a.sin_addr.s_addr=INADDR_ANY;
  int b=bind(s,(void*)&a,sizeof a); printf("bind :80: %s\n", b==0?"allowed":strerror(errno)); close(s);
  s=socket(AF_INET,SOCK_STREAM,0); a.sin_port=htons(8081); b=bind(s,(void*)&a,sizeof a); printf("bind :8081: %s\n", b==0?"allowed":strerror(errno)); close(s);
  int p=socket(AF_INET,SOCK_DGRAM,IPPROTO_ICMP); if(p<0){ printf("ping socket: %s\n",strerror(errno)); return 1; }
  unsigned char m[16]={8,0,0,0,0,0,0,1,'n','e','x','!'}; unsigned short c=ck(m,12); m[2]=c>>8; m[3]=c&255;
  struct sockaddr_in d={0}; d.sin_family=AF_INET; inet_pton(AF_INET,"127.0.0.1",&d.sin_addr);
  int sn=sendto(p,m,12,0,(void*)&d,sizeof d); unsigned char rb[64]; int rn=recv(p,rb,sizeof rb,0);
  printf("ping socket: sent %d, reply %d bytes type=%d payload=%.4s\n",sn,rn,rn>0?rb[0]:-1,rn>=12?(char*)rb+8:"");
  printf((rn>=12&&rb[0]==0)?"NETPERMS OK\n":"NETPERMS FAILED\n"); return 0; }
