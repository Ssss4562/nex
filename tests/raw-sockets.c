#include <sys/socket.h>
#include <netinet/in.h>
#include <netinet/ip.h>
#include <netinet/tcp.h>
#include <arpa/inet.h>
#include <net/if.h>
#include <ifaddrs.h>
#include <linux/if_packet.h>
#include <linux/if_ether.h>
#include <sys/ioctl.h>
#include <unistd.h>
#include <stdio.h>
#include <string.h>
#include <errno.h>
#include <fcntl.h>
#include <stdint.h>
static int fails;
#define CK(c,m) do{ if(c) printf("PASS %s\n",m); else { printf("FAIL %s (errno=%d)\n",m,errno); fails++; } }while(0)
static uint16_t csum(const void *p,int n,uint32_t s){ const uint8_t *b=p; for(;n>1;n-=2,b+=2) s+=(b[0]<<8)|b[1]; if(n) s+=b[0]<<8; while(s>>16) s=(s&0xffff)+(s>>16); return ~s; }
int main(void){
  /* 1. netlink via getifaddrs / if_nameindex */
  struct ifaddrs *ifa,*p; int nlo=0,neth=0;
  int r=getifaddrs(&ifa); CK(r==0,"getifaddrs (AF_NETLINK dump)");
  if(r==0){ for(p=ifa;p;p=p->ifa_next){ if(!p->ifa_addr||p->ifa_addr->sa_family!=AF_INET) continue; char b[32]; inet_ntop(AF_INET,&((struct sockaddr_in*)p->ifa_addr)->sin_addr,b,sizeof b); printf("  %s %s\n",p->ifa_name,b); if(!strcmp(p->ifa_name,"lo")) nlo=1; if(!strcmp(p->ifa_name,"eth0")) neth=1; } freeifaddrs(ifa); }
  CK(nlo,"lo has 127.0.0.1"); CK(neth,"eth0 has an address");
  CK(if_nametoindex("eth0")==2,"if_nametoindex(eth0)==2");
  /* 2. raw TCP with IP_HDRINCL: SYN to a local listener, expect SYN-ACK back on the raw socket */
  int ls=socket(AF_INET,SOCK_STREAM,0); struct sockaddr_in a={0}; a.sin_family=AF_INET; a.sin_port=htons(9099); a.sin_addr.s_addr=htonl(INADDR_LOOPBACK);
  CK(bind(ls,(void*)&a,sizeof a)==0 && listen(ls,4)==0,"listener on 127.0.0.1:9099");
  int rs=socket(AF_INET,SOCK_RAW,IPPROTO_TCP); CK(rs>=0,"raw TCP socket"); int one=1; CK(setsockopt(rs,IPPROTO_IP,IP_HDRINCL,&one,sizeof one)==0,"IP_HDRINCL");
  uint8_t pk[40]={0}; struct iphdr *ip=(void*)pk; struct tcphdr *th=(void*)(pk+20);
  ip->version=4; ip->ihl=5; ip->ttl=64; ip->protocol=IPPROTO_TCP; ip->saddr=htonl(INADDR_LOOPBACK); ip->daddr=htonl(INADDR_LOOPBACK); ip->tot_len=htons(40);
  th->source=htons(40000); th->dest=htons(9099); th->seq=htonl(1234); th->doff=5; th->syn=1; th->window=htons(1024);
  uint8_t ph[12+20]; memcpy(ph,&ip->saddr,4); memcpy(ph+4,&ip->daddr,4); ph[8]=0; ph[9]=6; ph[10]=0; ph[11]=20; memcpy(ph+12,th,20);
  th->check=htons(csum(ph,32,0));
  int sn=sendto(rs,pk,40,0,(void*)&a,sizeof a); CK(sn==40,"raw SYN sent");
  uint8_t rb[200]; int got=0; for(int i=0;i<20 && !got;i++){ int n=recv(rs,rb,sizeof rb,MSG_DONTWAIT); if(n>=40){ struct iphdr *ri=(void*)rb; struct tcphdr *rt=(void*)(rb+ri->ihl*4); if(ri->protocol==6 && rt->syn && rt->ack && ntohs(rt->source)==9099 && ntohl(rt->ack_seq)==1235) got=1; } else usleep(50000); }
  CK(got,"SYN-ACK received on the raw socket (ack=seq+1)");
  /* 3. AF_PACKET: ARP who-has the gateway on eth0 */
  int ps=socket(AF_PACKET,SOCK_RAW,htons(ETH_P_ARP)); CK(ps>=0,"AF_PACKET socket");
  struct ifreq ifr; memset(&ifr,0,sizeof ifr); strcpy(ifr.ifr_name,"eth0"); CK(ioctl(ps,SIOCGIFINDEX,&ifr)==0 && ifr.ifr_ifindex==2,"SIOCGIFINDEX");
  int idx=ifr.ifr_ifindex; uint8_t mac[6]; CK(ioctl(ps,SIOCGIFHWADDR,&ifr)==0,"SIOCGIFHWADDR"); memcpy(mac,ifr.ifr_hwaddr.sa_data,6);
  struct sockaddr_ll sl; memset(&sl,0,sizeof sl); sl.sll_family=AF_PACKET; sl.sll_protocol=htons(ETH_P_ARP); sl.sll_ifindex=idx; CK(bind(ps,(void*)&sl,sizeof sl)==0,"bind(sockaddr_ll)");
  uint8_t fr[42]; memset(fr,0xff,6); memcpy(fr+6,mac,6); fr[12]=0x08; fr[13]=0x06; uint8_t arp[28]={0,1,8,0,6,4,0,1}; memcpy(arp+8,mac,6); arp[14]=10;arp[15]=0;arp[16]=2;arp[17]=15; arp[24]=10;arp[25]=0;arp[26]=2;arp[27]=2; memcpy(fr+14,arp,28);
  CK(send(ps,fr,42,0)==42,"ARP request sent as a raw frame");
  got=0; for(int i=0;i<40 && !got;i++){ struct sockaddr_ll from; socklen_t fl=sizeof from; int n=recvfrom(ps,rb,sizeof rb,MSG_DONTWAIT,(void*)&from,&fl); if(n>=42 && rb[12]==8 && rb[13]==6 && rb[20]==0 && rb[21]==2 && from.sll_pkttype!=4) got=1; else usleep(50000); }
  CK(got,"ARP reply captured (pkttype != outgoing)");
  int cap=socket(AF_PACKET,SOCK_DGRAM,htons(ETH_P_ALL)); CK(cap>=0,"ETH_P_ALL SOCK_DGRAM socket");
  printf(fails?"RAW FAILED (%d)\n":"RAW OK\n",fails); return fails!=0; }
