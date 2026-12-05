#include <pthread.h>
#include <stdio.h>
#include <unistd.h>
#include <signal.h>
#include <semaphore.h>
#include <stdlib.h>
#include <time.h>
#include <errno.h>
#include <sys/wait.h>
#include <string.h>
static volatile int got;
static void h(int s){ got++; }
static void *sleeper(void *a){ struct timespec t={0,50000000}; nanosleep(&t,0); return 0; }
static void *det(void *a){ *(volatile int*)a=1; return 0; }
static void *waitsig(void *a){ for(int i=0;i<200 && !got;i++){ struct timespec t={0,10000000}; nanosleep(&t,0);} return (void*)(long)got; }
static void *forever(void *a){ for(;;) pause(); }
static void *forker(void *a){ pid_t p=fork(); if(!p) _exit(7); int st; waitpid(p,&st,0); return (void*)(long)WEXITSTATUS(st); }
int main(int argc,char**argv){
  if(argc>1 && !strcmp(argv[1],"exec")){ puts("exec'd ok"); return 0; }
  signal(SIGUSR1,h);
  pthread_t t; void*rv;
  // 1 timed wait
  sem_t s; sem_init(&s,0,0); struct timespec ts; clock_gettime(CLOCK_REALTIME,&ts); ts.tv_nsec+=100000000; if(ts.tv_nsec>=1000000000){ts.tv_sec++;ts.tv_nsec-=1000000000;}
  int r=sem_timedwait(&s,&ts); printf("1 sem_timedwait: r=%d errno_timedout=%d\n",r,errno==ETIMEDOUT);
  // 2 sleep in thread
  pthread_create(&t,0,sleeper,0); pthread_join(t,0); puts("2 sleeper joined");
  // 3 detached
  volatile int flag=0; pthread_attr_t at; pthread_attr_init(&at); pthread_attr_setdetachstate(&at,PTHREAD_CREATE_DETACHED);
  pthread_create(&t,&at,det,(void*)&flag); for(int i=0;i<100&&!flag;i++) usleep(10000); printf("3 detached ran=%d\n",flag);
  // 4 pthread_kill to a thread
  pthread_create(&t,0,waitsig,0); usleep(50000); pthread_kill(t,SIGUSR1); pthread_join(t,&rv); printf("4 pthread_kill handled=%ld\n",(long)rv);
  // 5 raise in main
  got=0; raise(SIGUSR1); printf("5 raise handled=%d\n",got);
  // 6 fork from thread
  pthread_create(&t,0,forker,0); pthread_join(t,&rv); printf("6 fork in thread child status=%ld\n",(long)rv);
  // 7 cancel
  pthread_create(&t,0,forever,0); usleep(50000); pthread_cancel(t); pthread_join(t,&rv); printf("7 cancel joined canceled=%d\n",rv==PTHREAD_CANCELED);
  // 8 many threads
  int ok=0; for(int i=0;i<40;i++){ pthread_t x; if(pthread_create(&x,0,sleeper,0)) break; pthread_join(x,0); ok++; } printf("8 create/join x40 ok=%d\n",ok);
  // 9 exec from threaded process (child process)
  pid_t p=fork(); if(!p){ pthread_create(&t,0,forever,0); usleep(30000); execl("/usr/bin/t-threads-stress","t","exec",(char*)0); _exit(99);} int st; waitpid(p,&st,0); printf("9 exec with live thread: status=%d\n",WEXITSTATUS(st));
  // 10 exit() from main while a thread is blocked
  pthread_create(&t,0,forever,0); usleep(30000); puts("10 exiting with live thread"); fflush(stdout); exit(3);
}
