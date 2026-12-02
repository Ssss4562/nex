#include "sha1.h"
#include <string.h>
#define ROL(x,n) (((x)<<(n))|((x)>>(32-(n))))
static void blk(SHA1_CTX *c,const uint8_t *p){
    uint32_t w[80],a,b,d,e,f,k,t,cc; int i;
    for(i=0;i<16;i++) w[i]=((uint32_t)p[i*4]<<24)|(p[i*4+1]<<16)|(p[i*4+2]<<8)|p[i*4+3];
    for(;i<80;i++) w[i]=ROL(w[i-3]^w[i-8]^w[i-14]^w[i-16],1);
    a=c->h[0]; b=c->h[1]; cc=c->h[2]; d=c->h[3]; e=c->h[4];
    for(i=0;i<80;i++){
        if(i<20){f=(b&cc)|(~b&d);k=0x5A827999;} else if(i<40){f=b^cc^d;k=0x6ED9EBA1;}
        else if(i<60){f=(b&cc)|(b&d)|(cc&d);k=0x8F1BBCDC;} else {f=b^cc^d;k=0xCA62C1D6;}
        t=ROL(a,5)+f+e+k+w[i]; e=d; d=cc; cc=ROL(b,30); b=a; a=t;
    }
    c->h[0]+=a; c->h[1]+=b; c->h[2]+=cc; c->h[3]+=d; c->h[4]+=e;
}
void SHA1Init(SHA1_CTX *c){ c->h[0]=0x67452301; c->h[1]=0xEFCDAB89; c->h[2]=0x98BADCFE; c->h[3]=0x10325476; c->h[4]=0xC3D2E1F0; c->len=0; c->n=0; }
void SHA1Update(SHA1_CTX *c,const void *d,unsigned int n){
    const uint8_t *p=d; c->len+=n;
    while(n--){ c->buf[c->n++]=*p++; if(c->n==64){ blk(c,c->buf); c->n=0; } }
}
void SHA1Final(unsigned char out[20],SHA1_CTX *c){
    uint64_t bits=c->len*8; uint8_t pad=0x80; SHA1Update(c,&pad,1); pad=0;
    while(c->n!=56) SHA1Update(c,&pad,1);
    uint8_t l[8]; for(int i=0;i<8;i++) l[i]=bits>>(56-8*i); SHA1Update(c,l,8);
    for(int i=0;i<5;i++){ out[i*4]=c->h[i]>>24; out[i*4+1]=c->h[i]>>16; out[i*4+2]=c->h[i]>>8; out[i*4+3]=c->h[i]; }
}
