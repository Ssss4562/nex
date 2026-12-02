#include <netdb.h>
#include <stdio.h>
#include <string.h>
#include <arpa/inet.h>
int main(int c,char**v){
    struct addrinfo h,*r; memset(&h,0,sizeof h); h.ai_family=AF_INET; h.ai_socktype=SOCK_STREAM;
    int e=getaddrinfo(c>1?v[1]:"foo.test",NULL,&h,&r);
    printf("getaddrinfo=%d (%s)\n",e,e?gai_strerror(e):"ok");
    if(!e){ char b[64]; inet_ntop(AF_INET,&((struct sockaddr_in*)r->ai_addr)->sin_addr,b,sizeof b); printf("addr=%s\n",b); }
    return 0;
}
