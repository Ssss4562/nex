#include <sys/soundcard.h>
#include <sys/ioctl.h>
#include <sys/wait.h>
#include <fcntl.h>
#include <math.h>
#include <stdio.h>
#include <stdint.h>
#include <unistd.h>
/* two simultaneous streams: 440 Hz stereo/48000 and 660 Hz mono/22050; then a third at half master volume */
static void tone(double hz,int rate,int ch,double secs,int amp){
  int fd=open("/dev/dsp",O_WRONLY); if(fd<0){ perror("open dsp"); _exit(2); }
  int v=AFMT_S16_LE; ioctl(fd,SNDCTL_DSP_SETFMT,&v); v=ch; ioctl(fd,SNDCTL_DSP_CHANNELS,&v); v=rate; ioctl(fd,SNDCTL_DSP_SPEED,&v);
  int16_t buf[2048]; long total=(long)(secs*rate), t=0;
  while(t<total){ int n=0; while(n<1024 && t<total){ int16_t s=(int16_t)(amp*sin(2*M_PI*hz*t/rate)); buf[n*ch]=s; if(ch==2) buf[n*ch+1]=s; n++; t++; } write(fd,buf,n*ch*2); }
  close(fd); _exit(0); }
int main(void){
  int m=open("/dev/mixer",O_RDWR); int vol=100|(100<<8); ioctl(m,MIXER_WRITE(SOUND_MIXER_VOLUME),&vol);
  pid_t a=fork(); if(!a) tone(440,48000,2,3.0,8000);
  pid_t b=fork(); if(!b) tone(660,22050,1,3.0,8000);
  int st; waitpid(a,&st,0); waitpid(b,&st,0); puts("MIXED PHASE DONE");
  vol=50|(50<<8); ioctl(m,MIXER_WRITE(SOUND_MIXER_VOLUME),&vol); ioctl(m,MIXER_READ(SOUND_MIXER_VOLUME),&vol); printf("master volume now %d\n",vol&0xff);
  pid_t c=fork(); if(!c) tone(1000,48000,2,2.0,8000); waitpid(c,&st,0);
  puts("AUDIO MIX OK"); return 0; }
