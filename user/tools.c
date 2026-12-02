#include "nx.h"

static int slurp_to(int in, int out){ char b[1024]; int n; while((n=read(in,b,sizeof b))>0) if(write(out,b,n)<0) return -1; return 0; }
static void ts(uint32_t t, char *o){
    uint32_t days=t/86400, s=t%86400; int y=1970;
    for(;;){ int yl=((y%4==0&&y%100!=0)||y%400==0)?366:365; if(days<(uint32_t)yl) break; days-=yl; y++; }
    static const int ml[]={31,28,31,30,31,30,31,31,30,31,30,31}; int m=0;
    for(;;){ int d=ml[m]+((m==1&&((y%4==0&&y%100!=0)||y%400==0))?1:0); if(days<(uint32_t)d) break; days-=d; m++; }
    snprintf(o,32,"%04d-%02d-%02d %02d:%02d:%02d",y,m+1,(int)days+1,(int)(s/3600),(int)(s%3600/60),(int)(s%60));
}

#ifdef TOOL_cat
int main(int argc,char **argv){
    if(argc<2){ slurp_to(0,1); return 0; }
    int rc=0;
    for(int i=1;i<argc;i++){ int fd=open(argv[i],O_RDONLY); if(fd<0){ fprintf(2,"cat: %s: no such file\n",argv[i]); rc=1; continue; } slurp_to(fd,1); close(fd); }
    return rc;
}
#endif
#ifdef TOOL_echo
int main(int argc,char **argv){
    int i=1,nl=1; if(argc>1&&!strcmp(argv[1],"-n")){ nl=0; i=2; }
    for(;i<argc;i++){ write(1,argv[i],strlen(argv[i])); if(i<argc-1) write(1," ",1); }
    if(nl) write(1,"\n",1); return 0;
}
#endif
#ifdef TOOL_ls
static int lflag,aflag;
static void show(const char *dir,const char *name,int type,int size,uint32_t mt){
    const char *col= type==T_DIR?"\x1b[1;34m": type==T_DEV?"\x1b[1;33m": type==T_SOCK?"\x1b[1;35m":"";
    if(lflag){ char t[32]; ts(mt,t); printf("%c %8d %s %s%s\x1b[0m\n",type==T_DIR?'d':type==T_DEV?'c':type==T_SOCK?'s':'-',size,t,col,name); }
    else printf("%s%s\x1b[0m  ",col,name);
    (void)dir;
}
static int list(const char *path){
    struct nx_stat st; if(stat(path,&st)<0){ fprintf(2,"ls: %s: no such file or directory\n",path); return 1; }
    if(st.type!=T_DIR){ show("",path,st.type,st.size,st.mtime); if(!lflag) puts(""); return 0; }
    int fd=open(path,O_RDONLY); struct nx_dirent de[8]; int k, cnt=0;
    char *names[512]; int types[512];
    while((k=getdents(fd,de,sizeof de))>0) for(int i=0;i<k&&cnt<512;i++){
        if(!aflag && de[i].name[0]=='.') continue;
        names[cnt]=strcpy(malloc(strlen(de[i].name)+1),de[i].name); types[cnt++]=de[i].type;
    }
    close(fd);
    for(int i=1;i<cnt;i++){ char *kn=names[i]; int kt=types[i]; int j=i-1; while(j>=0&&strcmp(names[j],kn)>0){ names[j+1]=names[j]; types[j+1]=types[j]; j--; } names[j+1]=kn; types[j+1]=kt; }
    for(int i=0;i<cnt;i++){
        struct nx_stat s2={0}; char full[200]; snprintf(full,200,"%s/%s",path,names[i]);
        if(lflag) stat(full,&s2);
        show(path,names[i],types[i],s2.size,s2.mtime);
        free(names[i]);
    }
    if(!lflag) puts("");
    return 0;
}
int main(int argc,char **argv){
    int n=0; char *paths[16];
    for(int i=1;i<argc;i++){
        if(argv[i][0]=='-'){ for(char *p=argv[i]+1;*p;p++){ if(*p=='l') lflag=1; if(*p=='a') aflag=1; } }
        else if(n<16) paths[n++]=argv[i];
    }
    if(!n) paths[n++]=".";
    int rc=0;
    for(int i=0;i<n;i++){ if(n>1) printf("%s:\n",paths[i]); rc|=list(paths[i]); }
    return rc;
}
#endif
#ifdef TOOL_mkdir
int main(int argc,char **argv){ int rc=0; for(int i=1;i<argc;i++) if(mkdir(argv[i])<0){ fprintf(2,"mkdir: cannot create %s\n",argv[i]); rc=1; } return rc; }
#endif
#ifdef TOOL_rmdir
int main(int argc,char **argv){ int rc=0; for(int i=1;i<argc;i++) if(rmdir(argv[i])<0){ fprintf(2,"rmdir: failed %s\n",argv[i]); rc=1; } return rc; }
#endif
#ifdef TOOL_touch
int main(int argc,char **argv){ for(int i=1;i<argc;i++){ int fd=open(argv[i],O_WRONLY|O_CREAT|O_APPEND); if(fd>=0) close(fd); } return 0; }
#endif
#ifdef TOOL_rm
static void rmr(const char *p){
    struct nx_stat st; if(stat(p,&st)<0) return;
    if(st.type==T_DIR){
        int fd=open(p,O_RDONLY); struct nx_dirent de[4]; int k; char *names[256]; int n=0;
        while((k=getdents(fd,de,sizeof de))>0) for(int i=0;i<k&&n<256;i++) if(strcmp(de[i].name,".")&&strcmp(de[i].name,"..")) names[n++]=strcpy(malloc(strlen(de[i].name)+1),de[i].name);
        close(fd);
        for(int i=0;i<n;i++){ char full[200]; snprintf(full,200,"%s/%s",p,names[i]); rmr(full); free(names[i]); }
    }
    unlink(p);
}
int main(int argc,char **argv){
    int r=0,rc=0;
    for(int i=1;i<argc;i++){
        if(!strcmp(argv[i],"-r")||!strcmp(argv[i],"-rf")||!strcmp(argv[i],"-f")){ r=1; continue; }
        struct nx_stat st; if(stat(argv[i],&st)<0){ fprintf(2,"rm: %s: no such file\n",argv[i]); rc=1; continue; }
        if(st.type==T_DIR && !r){ fprintf(2,"rm: %s is a directory (use -r)\n",argv[i]); rc=1; continue; }
        rmr(argv[i]);
    }
    return rc;
}
#endif
#ifdef TOOL_cp
int main(int argc,char **argv){
    if(argc!=3){ fprintf(2,"usage: cp src dst\n"); return 1; }
    int a=open(argv[1],O_RDONLY); if(a<0){ fprintf(2,"cp: %s: no such file\n",argv[1]); return 1; }
    char dst[200]; strncpy(dst,argv[2],199); struct nx_stat st;
    if(stat(dst,&st)==0 && st.type==T_DIR){ const char *b=strrchr(argv[1],'/'); snprintf(dst,200,"%s/%s",argv[2],b?b+1:argv[1]); }
    int b=open(dst,O_WRONLY|O_CREAT|O_TRUNC); if(b<0){ fprintf(2,"cp: cannot create %s\n",dst); return 1; }
    slurp_to(a,b); return 0;
}
#endif
#ifdef TOOL_mv
int main(int argc,char **argv){ if(argc!=3){ fprintf(2,"usage: mv src dst\n"); return 1; } if(rename(argv[1],argv[2])<0){ fprintf(2,"mv: failed\n"); return 1; } return 0; }
#endif
#ifdef TOOL_pwd
int main(void){ char b[128]; getcwd(b,128); puts(b); return 0; }
#endif
#ifdef TOOL_ps
int main(void){
    struct psinfo p[64]; int n=psinfo(p,64);
    printf("  PID  PPID STATE  TICKS COMMAND\n");
    static const char *st[]={"?","run","sleep","zombie"};
    for(int i=0;i<n;i++) printf("%5d %5d %-6s %5u %s\n",p[i].pid,p[i].ppid,st[p[i].state&3],p[i].ticks,p[i].name);
    return 0;
}
#endif
#ifdef TOOL_kill
int main(int argc,char **argv){ int rc=0; for(int i=1;i<argc;i++){ if(argv[i][0]=='-') continue; if(kill(atoi(argv[i]))<0){ fprintf(2,"kill: %s: failed\n",argv[i]); rc=1; } } return rc; }
#endif
#ifdef TOOL_uname
int main(int argc,char **argv){
    if(argc>1&&!strcmp(argv[1],"-a")) puts("Nex nex 2.0 #1 i386 Nex"); else puts("Nex"); return 0;
}
#endif
#ifdef TOOL_uptime
int main(void){ struct meminfo m; meminfo(&m); int s=m.ticks/100; printf("up %d:%02d:%02d, %u tasks\n",s/3600,s%3600/60,s%60,m.ntasks); return 0; }
#endif
#ifdef TOOL_free
int main(void){
    struct meminfo m; meminfo(&m);
    printf("             total       used       free\n");
    printf("Mem:    %8u K %8u K %8u K\n",m.total_pages*4,(m.total_pages-m.free_pages)*4,m.free_pages*4);
    printf("Heap:   %8u K %8u K %8u K\n",m.heap_size/1024,m.heap_used/1024,(m.heap_size-m.heap_used)/1024);
    return 0;
}
#endif
#ifdef TOOL_dmesg
int main(void){ static char b[16384]; int n=klog(b,sizeof b); write(1,b,n); return 0; }
#endif
#ifdef TOOL_clear
int main(void){ write(1,"\x1b[2J\x1b[H",7); return 0; }
#endif
#ifdef TOOL_wc
int main(int argc,char **argv){
    int fd=argc>1?open(argv[1],O_RDONLY):0; if(fd<0){ fprintf(2,"wc: no such file\n"); return 1; }
    int l=0,w=0,c=0,in=0,n; char b[512];
    while((n=read(fd,b,sizeof b))>0) for(int i=0;i<n;i++){ c++; if(b[i]=='\n') l++; if(isspace(b[i])) in=0; else if(!in){ in=1; w++; } }
    printf("%d %d %d\n",l,w,c); return 0;
}
#endif
#ifdef TOOL_head
int main(int argc,char **argv){
    int lines=10,fd=0;
    for(int i=1;i<argc;i++){ if(!strcmp(argv[i],"-n")&&i+1<argc) lines=atoi(argv[++i]); else { fd=open(argv[i],O_RDONLY); if(fd<0){ fprintf(2,"head: no such file\n"); return 1; } } }
    char c; while(lines>0 && read(fd,&c,1)>0){ write(1,&c,1); if(c=='\n') lines--; } return 0;
}
#endif
#ifdef TOOL_tail
int main(int argc,char **argv){
    int lines=10,fd=0;
    for(int i=1;i<argc;i++){ if(!strcmp(argv[i],"-n")&&i+1<argc) lines=atoi(argv[++i]); else { fd=open(argv[i],O_RDONLY); if(fd<0){ fprintf(2,"tail: no such file\n"); return 1; } } }
    int cap=1<<16,len=0; char *b=malloc(cap); int n;
    while((n=read(fd,b+len,cap-len))>0){ len+=n; if(len==cap){ cap*=2; b=realloc(b,cap); } }
    int cnt=0,i=len; if(i>0&&b[i-1]=='\n') i--;
    while(i>0){ if(b[i-1]=='\n'&&++cnt==lines) break; i--; }
    write(1,b+i,len-i); return 0;
}
#endif
#ifdef TOOL_grep
int main(int argc,char **argv){
    if(argc<2){ fprintf(2,"usage: grep pattern [file]\n"); return 1; }
    int fd=argc>2?open(argv[2],O_RDONLY):0; if(fd<0){ fprintf(2,"grep: no such file\n"); return 1; }
    char line[512]; int ll=0,n,found=0; char b[256];
    while((n=read(fd,b,sizeof b))>0) for(int i=0;i<n;i++){
        if(b[i]=='\n'||ll==511){ line[ll]=0; if(strstr(line,argv[1])){ puts(line); found=1; } ll=0; } else line[ll++]=b[i];
    }
    return found?0:1;
}
#endif
#ifdef TOOL_sleep
int main(int argc,char **argv){ if(argc>1) msleep(atoi(argv[1])*1000); return 0; }
#endif
#ifdef TOOL_date
int main(void){ char t[32]; ts(time(),t); puts(t); return 0; }
#endif
#ifdef TOOL_reboot
int main(void){ sys_reboot(1); return 0; }
#endif
#ifdef TOOL_poweroff
int main(void){ printf("Powering off...\n"); sys_reboot(2); return 0; }
#endif
#ifdef TOOL_hexdump
int main(int argc,char **argv){
    int fd=argc>1?open(argv[1],O_RDONLY):0; if(fd<0){ fprintf(2,"hexdump: no such file\n"); return 1; }
    uint8_t b[16]; int n,off=0;
    while((n=read(fd,b,16))>0){
        printf("%08x  ",off); for(int i=0;i<16;i++){ if(i<n) printf("%02x ",b[i]); else printf("   "); }
        printf(" |"); for(int i=0;i<n;i++) putchar(b[i]>=32&&b[i]<127?b[i]:'.'); printf("|\n"); off+=n;
    }
    return 0;
}
#endif
#ifdef TOOL_tee
int main(int argc,char **argv){ int fd=argc>1?open(argv[1],O_WRONLY|O_CREAT|O_TRUNC):-1; char b[512]; int n; while((n=read(0,b,sizeof b))>0){ write(1,b,n); if(fd>=0) write(fd,b,n); } return 0; }
#endif
#ifdef TOOL_startx
int main(void){
    char *a[]={"/bin/Xnex",NULL};
    int pid=fork(); if(pid==0){ execve("/bin/Xnex",a); printf("startx: /bin/Xnex missing\n"); exit(1); }
    int st; waitpid(pid,&st); return st;
}
#endif
