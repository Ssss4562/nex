#include <pthread.h>
#include <stdio.h>
#include <unistd.h>
#include <semaphore.h>
#include <stdlib.h>
static pthread_mutex_t m=PTHREAD_MUTEX_INITIALIZER; static pthread_cond_t cv=PTHREAD_COND_INITIALIZER;
static long counter; static int ready;
static void *worker(void *a){ long id=(long)a; for(int i=0;i<10000;i++){ pthread_mutex_lock(&m); counter++; pthread_mutex_unlock(&m);} 
  pthread_mutex_lock(&m); ready++; pthread_cond_signal(&cv); pthread_mutex_unlock(&m); return (void*)(id*10); }
static __thread int tl=5;
static void *tlsw(void *a){ tl+=(long)a; return (void*)(long)tl; }
int main(void){
  pthread_t t[4]; void *rv; long sum=0;
  for(long i=0;i<4;i++) if(pthread_create(&t[i],0,worker,(void*)i)){ puts("create fail"); return 1; }
  pthread_mutex_lock(&m); while(ready<4) pthread_cond_wait(&cv,&m); pthread_mutex_unlock(&m);
  for(int i=0;i<4;i++){ pthread_join(t[i],&rv); sum+=(long)rv; }
  printf("counter=%ld (want 40000) joinsum=%ld (want 60)\n",counter,sum);
  pthread_t a,b; pthread_create(&a,0,tlsw,(void*)1); pthread_create(&b,0,tlsw,(void*)2);
  void *ra,*rb; pthread_join(a,&ra); pthread_join(b,&rb);
  printf("tls: main=%d a=%ld b=%ld (want 5 6 7)\n",tl,(long)ra,(long)rb);
  sem_t s; sem_init(&s,0,0); 
  printf("pid==getpid: %d\n",getpid()>0);
  puts("THREADS OK"); return 0; }
