#define _GNU_SOURCE
#include <sys/socket.h>
#include <sys/mman.h>
#include <sys/ioctl.h>
#include <linux/if_packet.h>
#include <linux/if_ether.h>
#include <net/if.h>
#include <poll.h>
#include <unistd.h>
#include <stdio.h>
#include <string.h>
#include <stdint.h>
#include <arpa/inet.h>
#include <errno.h>
int main(void){
  int fd=socket(AF_PACKET,SOCK_RAW,htons(ETH_P_ALL)); if(fd<0){ perror("socket"); return 1; }
  int v=TPACKET_V2; if(setsockopt(fd,SOL_PACKET,PACKET_VERSION,&v,sizeof v)<0){ perror("PACKET_VERSION"); return 1; }
  int hl=TPACKET_V2; socklen_t l=sizeof hl; if(getsockopt(fd,SOL_PACKET,PACKET_HDRLEN,&hl,&l)<0){ perror("HDRLEN"); return 1; } printf("hdrlen=%d\n",hl);
  struct tpacket_req rq={ .tp_block_size=4096, .tp_block_nr=4, .tp_frame_size=2048, .tp_frame_nr=8 };
  if(setsockopt(fd,SOL_PACKET,PACKET_RX_RING,&rq,sizeof rq)<0){ perror("RX_RING"); return 1; }
  uint8_t *ring=mmap(0,4096*4,PROT_READ|PROT_WRITE,MAP_SHARED,fd,0); if(ring==MAP_FAILED){ perror("mmap"); return 1; }
  struct ifreq ifr={0}; strcpy(ifr.ifr_name,"eth0"); ioctl(fd,SIOCGIFINDEX,&ifr); int idx=ifr.ifr_ifindex; ioctl(fd,SIOCGIFHWADDR,&ifr); uint8_t mac[6]; memcpy(mac,ifr.ifr_hwaddr.sa_data,6);
  struct sockaddr_ll sl={0}; sl.sll_family=AF_PACKET; sl.sll_protocol=htons(ETH_P_ALL); sl.sll_ifindex=idx; if(bind(fd,(void*)&sl,sizeof sl)<0){ perror("bind"); return 1; }
  uint8_t fr[42]; memset(fr,0xff,6); memcpy(fr+6,mac,6); fr[12]=8; fr[13]=6; uint8_t arp[28]={0,1,8,0,6,4,0,1}; memcpy(arp+8,mac,6); arp[14]=10;arp[16]=2;arp[17]=15; arp[24]=10;arp[26]=2;arp[27]=2; memcpy(fr+14,arp,28);
  int tx=socket(AF_PACKET,SOCK_RAW,0); struct sockaddr_ll d={0}; d.sll_family=AF_PACKET; d.sll_ifindex=idx; d.sll_halen=6; memset(d.sll_addr,0xff,6);
  printf("sendto=%d\n",(int)sendto(tx,fr,42,0,(void*)&d,sizeof d));
  int out=0,in=0,arpreply=0; unsigned frame=0;
  for(int round=0;round<30;round++){
    struct pollfd p={fd,POLLIN,0}; int pr=poll(&p,1,200);
    for(;;){ volatile struct tpacket2_hdr *h=(void*)(ring+(frame%8)/2*4096+((frame%8)%2)*2048); if(!(h->tp_status&TP_STATUS_USER)) break;
      struct sockaddr_ll *sll=(void*)((uint8_t*)h+TPACKET_ALIGN(sizeof(struct tpacket2_hdr))); uint8_t *pk=(uint8_t*)h+h->tp_mac;
      if(sll->sll_pkttype==PACKET_OUTGOING) out++; else in++;
      if(h->tp_snaplen>=42 && pk[12]==8 && pk[13]==6 && pk[20]==0 && pk[21]==2 && sll->sll_pkttype!=PACKET_OUTGOING) arpreply=1;
      h->tp_status=TP_STATUS_KERNEL; frame++; }
    if(arpreply) break; (void)pr; }
  printf("frames: outgoing=%d incoming=%d arp_reply=%d\n",out,in,arpreply); printf(arpreply&&out?"RING OK\n":"RING FAILED\n"); return !(arpreply&&out); }
