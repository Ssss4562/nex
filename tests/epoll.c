#include <sys/epoll.h>
#include <sys/eventfd.h>
#include <sys/socket.h>
#include <pthread.h>
#include <unistd.h>
#include <stdio.h>
#include <string.h>
#include <fcntl.h>
#include <time.h>
#include <errno.h>
static int fails;
#define CHECK(c,msg) do{ if(!(c)){ printf("FAIL: %s\n",msg); fails++; } else printf("ok: %s\n",msg);}while(0)
static int efd_g;
static void *waker(void *a){ usleep(100000); uint64_t v=1; write(efd_g,&v,8); return 0; }
int main(void){
  struct epoll_event ev, out[8]; int n;
  int ep=epoll_create1(EPOLL_CLOEXEC); CHECK(ep>=0,"epoll_create1");
  int p[2]; pipe(p);
  ev.events=EPOLLIN; ev.data.u64=0x1122334455667788ull; CHECK(epoll_ctl(ep,EPOLL_CTL_ADD,p[0],&ev)==0,"ctl add pipe");
  CHECK(epoll_ctl(ep,EPOLL_CTL_ADD,p[0],&ev)==-1 && errno==EEXIST,"add twice -> EEXIST");
  n=epoll_wait(ep,out,8,0); CHECK(n==0,"nothing ready");
  struct timespec a,b; clock_gettime(CLOCK_MONOTONIC,&a); n=epoll_wait(ep,out,8,200); clock_gettime(CLOCK_MONOTONIC,&b);
  long ms=(b.tv_sec-a.tv_sec)*1000+(b.tv_nsec-a.tv_nsec)/1000000; CHECK(n==0 && ms>=180 && ms<400,"timeout 200ms honoured");
  write(p[1],"x",1); n=epoll_wait(ep,out,8,1000); CHECK(n==1 && out[0].events==EPOLLIN && out[0].data.u64==0x1122334455667788ull,"pipe readable + 64-bit data");
  n=epoll_wait(ep,out,8,0); CHECK(n==1,"level-triggered reports again");
  char c; read(p[0],&c,1); n=epoll_wait(ep,out,8,0); CHECK(n==0,"drained -> no event");
  // edge triggered
  int q[2]; pipe(q); ev.events=EPOLLIN|EPOLLET; ev.data.fd=q[0]; epoll_ctl(ep,EPOLL_CTL_ADD,q[0],&ev);
  write(q[1],"ab",2); n=epoll_wait(ep,out,8,0); CHECK(n==1,"ET first report");
  n=epoll_wait(ep,out,8,0); CHECK(n==0,"ET no repeat");
  epoll_ctl(ep,EPOLL_CTL_DEL,q[0],0);
  // oneshot
  ev.events=EPOLLIN|EPOLLONESHOT; ev.data.fd=7; epoll_ctl(ep,EPOLL_CTL_ADD,q[0],&ev);
  n=epoll_wait(ep,out,8,0); CHECK(n==1,"oneshot fires"); n=epoll_wait(ep,out,8,0); CHECK(n==0,"oneshot disabled");
  ev.events=EPOLLIN|EPOLLONESHOT; epoll_ctl(ep,EPOLL_CTL_MOD,q[0],&ev); n=epoll_wait(ep,out,8,0); CHECK(n==1,"MOD re-arms");
  epoll_ctl(ep,EPOLL_CTL_DEL,q[0],0);
  // hup
  close(p[1]); n=epoll_wait(ep,out,8,500); CHECK(n==1 && (out[0].events&EPOLLHUP),"HUP when writer closed");
  epoll_ctl(ep,EPOLL_CTL_DEL,p[0],0);
  // socketpair + out
  int sv[2]; socketpair(AF_UNIX,SOCK_STREAM,0,sv); ev.events=EPOLLIN|EPOLLOUT; ev.data.fd=sv[0]; epoll_ctl(ep,EPOLL_CTL_ADD,sv[0],&ev);
  n=epoll_wait(ep,out,8,0); CHECK(n==1 && out[0].events==EPOLLOUT,"socketpair writable only");
  write(sv[1],"hi",2); n=epoll_wait(ep,out,8,0); CHECK(n==1 && out[0].events==(EPOLLIN|EPOLLOUT),"socketpair in+out");
  epoll_ctl(ep,EPOLL_CTL_DEL,sv[0],0);
  // eventfd woken by another thread
  efd_g=eventfd(0,0); ev.events=EPOLLIN; ev.data.fd=efd_g; epoll_ctl(ep,EPOLL_CTL_ADD,efd_g,&ev);
  pthread_t t; pthread_create(&t,0,waker,0);
  clock_gettime(CLOCK_MONOTONIC,&a); n=epoll_wait(ep,out,8,-1); clock_gettime(CLOCK_MONOTONIC,&b);
  ms=(b.tv_sec-a.tv_sec)*1000+(b.tv_nsec-a.tv_nsec)/1000000; CHECK(n==1 && ms>=80 && ms<500,"blocked epoll_wait woken by thread via eventfd");
  uint64_t v; read(efd_g,&v,8); CHECK(v==1,"eventfd value"); pthread_join(t,0);
  int nb=eventfd(0,EFD_NONBLOCK); CHECK(read(nb,&v,8)==-1 && errno==EAGAIN,"eventfd nonblock EAGAIN");
  int sm=eventfd(3,EFD_SEMAPHORE); read(sm,&v,8); CHECK(v==1,"eventfd semaphore");
  // closing last fd removes registration
  int r[2]; pipe(r); ev.events=EPOLLIN; epoll_ctl(ep,EPOLL_CTL_ADD,r[0],&ev); write(r[1],"z",1); close(r[0]);
  n=epoll_wait(ep,out,8,0); CHECK(n==0,"closed fd auto-removed");
  // nested
  int ep2=epoll_create1(0); int s2[2]; pipe(s2); ev.events=EPOLLIN; ev.data.fd=s2[0]; epoll_ctl(ep2,EPOLL_CTL_ADD,s2[0],&ev);
  ev.events=EPOLLIN; ev.data.fd=ep2; epoll_ctl(ep,EPOLL_CTL_ADD,ep2,&ev);
  n=epoll_wait(ep,out,8,0); CHECK(n==0,"nested idle"); write(s2[1],"1",1); n=epoll_wait(ep,out,8,0); CHECK(n==1,"nested ready");
  CHECK(epoll_wait(-1,out,8,0)==-1 && errno==EBADF,"bad epfd EBADF");
  printf(fails?"EPOLL FAILED (%d)\n":"EPOLL OK\n",fails); return fails!=0;
}
