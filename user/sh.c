#include "nx.h"

#define MAXTOK 128
#define MAXHIST 64
static int last_status;
static int interactive, is_tty;
static char cwd[128];
static char *hist[MAXHIST]; static int nhist;
static char vars[32][2][64]; static int nvars;

static const char *getvar(const char *n){ for(int i=0;i<nvars;i++) if(!strcmp(vars[i][0],n)) return vars[i][1]; return NULL; }
static void setvar(const char *n, const char *v){
    for(int i=0;i<nvars;i++) if(!strcmp(vars[i][0],n)){ strncpy(vars[i][1],v,63); return; }
    if(nvars<32){ strncpy(vars[nvars][0],n,63); strncpy(vars[nvars][1],v,63); nvars++; }
}

/* ------------- line editor ------------- */
static void prompt_str(char *out){
    getcwd(cwd,sizeof cwd);
    snprintf(out,200,"\x1b[1;32mroot@nex\x1b[0m:\x1b[1;34m%s\x1b[0m# ",cwd);
}
static int cmp_str(const void *a, const void *b){ return strcmp(*(char**)a,*(char**)b); }
static void sort_strs(char **a, int n){ for(int i=1;i<n;i++){ char *k=a[i]; int j=i-1; while(j>=0&&strcmp(a[j],k)>0){a[j+1]=a[j];j--;} a[j+1]=k; } (void)cmp_str; }

static int list_dir(const char *dir, const char *prefix, char **out, int max, int cmd_mode){
    int fd=open(dir[0]?dir:".",O_RDONLY); if(fd<0) return 0;
    int n=0; struct nx_dirent de[8]; int k;
    while((k=getdents(fd,de,sizeof de))>0){
        for(int i=0;i<k && n<max;i++){
            if(!strcmp(de[i].name,".")||!strcmp(de[i].name,"..")) continue;
            if(strncmp(de[i].name,prefix,strlen(prefix))) continue;
            if(cmd_mode && de[i].type==T_DIR) continue;
            char *s=malloc(strlen(de[i].name)+2); strcpy(s,de[i].name);
            if(de[i].type==T_DIR && !cmd_mode) strcat(s,"/");
            out[n++]=s;
        }
    }
    close(fd); return n;
}
static void redraw(const char *prompt, char *buf, int len, int pos){
    write(1,"\r",1); write(1,prompt,strlen(prompt)); write(1,buf,len); write(1,"\x1b[K",3);
    if(len>pos){ char e[16]; int l=snprintf(e,sizeof e,"\x1b[%dD",len-pos); write(1,e,l); }
}
static void complete(const char *prompt, char *buf, int *len, int *pos, int max){
    int ws=*pos; while(ws>0 && buf[ws-1]!=' ') ws--;
    char word[128]; int wl=*pos-ws; if(wl>127) return; memcpy(word,buf+ws,wl); word[wl]=0;
    int first=1; for(int i=0;i<ws;i++) if(buf[i]!=' ') first=0;
    char *c[64]; int n=0;
    char dir[128]="", pre[64];
    char *sl=strrchr(word,'/');
    if (first && !sl){ n=list_dir("/bin",word,c,64,1); }
    else if (sl){ int dl=sl-word+1; memcpy(dir,word,dl); dir[dl]=0; strncpy(pre,sl+1,63); n=list_dir(dir,pre,c,64,0); }
    else { strncpy(pre,word,63); n=list_dir("",pre,c,64,0); }
    if(!n) return;
    const char *base = sl? sl+1 : word;
    sort_strs(c,n);
    int common=strlen(c[0]);
    for(int i=1;i<n;i++){ int j=0; while(j<common && c[i][j]==c[0][j]) j++; common=j; }
    int bl=strlen(base);
    if(common>bl || n==1){
        int add=common-bl; char ext[64]; memcpy(ext,c[0]+bl,add); ext[add]=0;
        if(n==1 && c[0][strlen(c[0])-1]!='/'){ strcat(ext," "); add++; }
        if(*len+add<max){ memmove(buf+*pos+add,buf+*pos,*len-*pos); memcpy(buf+*pos,ext,add); *len+=add; *pos+=add; }
    } else {
        write(1,"\n",1);
        for(int i=0;i<n;i++){ write(1,c[i],strlen(c[i])); write(1,"  ",2); }
        write(1,"\n",1);
    }
    for(int i=0;i<n;i++) free(c[i]);
    redraw(prompt,buf,*len,*pos);
}

static int read_line(char *buf, int max){
    char prompt[256]; prompt_str(prompt);
    if (!is_tty){
        if (interactive) write(1,prompt,strlen(prompt));
        int n=0; char ch;
        for(;;){ int r=read(0,&ch,1); if(r<=0){ if(n==0) return -1; break; } if(ch=='\n') break; if(n<max-1) buf[n++]=ch; }
        buf[n]=0; return n;
    }
    int fl=tty_flags(0);
    tty_setflags(0,0);
    write(1,prompt,strlen(prompt));
    int len=0,pos=0,hi=nhist; char saved[256]=""; int tabs=0;
    for(;;){
        unsigned char ch;
        if(read(0,&ch,1)<=0){ tty_setflags(0,fl); return -1; }
        if(ch!='\t') tabs=0;
        if(ch=='\n'||ch=='\r'){ write(1,"\n",1); break; }
        else if(ch==4){ if(len==0){ tty_setflags(0,fl); write(1,"\n",1); return -1; } }
        else if(ch==3){ write(1,"^C\n",3); len=0; buf[0]=0; break; }
        else if(ch==127||ch=='\b'){ if(pos>0){ memmove(buf+pos-1,buf+pos,len-pos); pos--; len--; redraw(prompt,buf,len,pos); } }
        else if(ch==1){ pos=0; redraw(prompt,buf,len,pos); }
        else if(ch==5){ pos=len; redraw(prompt,buf,len,pos); }
        else if(ch==21){ len=pos=0; redraw(prompt,buf,len,pos); }
        else if(ch==12){ write(1,"\x1b[2J\x1b[H",7); redraw(prompt,buf,len,pos); }
        else if(ch=='\t'){ complete(prompt,buf,&len,&pos,max); tabs++; }
        else if(ch==27){
            unsigned char s1,s2; if(read(0,&s1,1)<=0) continue; if(s1!='[') continue; if(read(0,&s2,1)<=0) continue;
            if(s2=='A'||s2=='B'){
                if(hi==nhist) { memcpy(saved,buf,len); saved[len]=0; }
                if(s2=='A' && hi>0) hi--; else if(s2=='B' && hi<nhist) hi++;
                const char *h = hi==nhist ? saved : hist[hi];
                len=strlen(h); if(len>max-1) len=max-1; memcpy(buf,h,len); pos=len; redraw(prompt,buf,len,pos);
            } else if(s2=='C'){ if(pos<len){ pos++; write(1,"\x1b[C",3); } }
            else if(s2=='D'){ if(pos>0){ pos--; write(1,"\x1b[D",3); } }
            else if(s2=='H'){ pos=0; redraw(prompt,buf,len,pos); }
            else if(s2=='F'){ pos=len; redraw(prompt,buf,len,pos); }
            else if(s2=='3'){ unsigned char t; read(0,&t,1); if(pos<len){ memmove(buf+pos,buf+pos+1,len-pos-1); len--; redraw(prompt,buf,len,pos); } }
        }
        else if(ch>=32 && ch<127 && len<max-1){
            memmove(buf+pos+1,buf+pos,len-pos); buf[pos++]=ch; len++;
            if(pos==len) write(1,&ch,1); else redraw(prompt,buf,len,pos);
        }
    }
    buf[len]=0; tty_setflags(0,fl);
    return len;
}

/* ------------- parsing ------------- */
enum { W, PIPE, LT, GT, GTGT, SEMI, AMP };
struct tok { int type; char *s; };
static struct tok toks[MAXTOK]; static int ntok;

static void add_tok(int t, const char *s){
    if(ntok>=MAXTOK) return;
    toks[ntok].type=t; toks[ntok].s= s? strcpy(malloc(strlen(s)+1),s) : NULL; ntok++;
}
static void free_toks(void){ for(int i=0;i<ntok;i++) if(toks[i].s) free(toks[i].s); ntok=0; }

static int tokenize(const char *line){
    char word[256]; int wl=0, inword=0;
    #define WADD(c) do{ if(wl<255) word[wl++]=(c); inword=1; }while(0)
    #define WFLUSH() do{ if(inword){ word[wl]=0; add_tok(W,word); wl=0; inword=0; } }while(0)
    for(const char *p=line;*p;p++){
        char c=*p;
        if(c==' '||c=='\t'){ WFLUSH(); }
        else if(c=='\''){ inword=1; p++; while(*p && *p!='\'') WADD(*p++); if(!*p){ fprintf(2,"sh: unterminated quote\n"); return -1; } }
        else if(c=='"'){ inword=1; p++; while(*p && *p!='"'){
                if(*p=='\\' && (p[1]=='"'||p[1]=='\\'||p[1]=='$')){ p++; WADD(*p++); continue; }
                if(*p=='$'){ char nm[32]; int nl=0; p++;
                    if(*p=='?'){ char t[12]; snprintf(t,12,"%d",last_status); for(char *q=t;*q;q++) WADD(*q); continue; }
                    int br=(*p=='{'); if(br) p++;
                    while((isalpha(*p)||isdigit(*p)||*p=='_') && nl<31) nm[nl++]=*p++;
                    nm[nl]=0; if(br && *p=='}') p++;
                    const char *v=getvar(nm); if(v) for(;*v;v++) WADD(*v); else if(!nl) WADD('$');
                    continue; }
                WADD(*p++); }
            if(!*p){ fprintf(2,"sh: unterminated quote\n"); return -1; } }
        else if(c=='\\' && p[1]){ p++; WADD(*p); }
        else if(c=='$'){ char nm[32]; int nl=0; p++;
            if(*p=='?'){ char t[12]; snprintf(t,12,"%d",last_status); for(char *q=t;*q;q++) WADD(*q); continue; }
            int br=(*p=='{'); if(br) p++;
            while((isalpha(*p)||isdigit(*p)||*p=='_') && nl<31) nm[nl++]=*p++;
            nm[nl]=0; if(br && *p=='}') p++; p--;
            const char *v=getvar(nm); if(v){ for(;*v;v++) WADD(*v); inword=1; } else if(!nl) WADD('$'); }
        else if(c=='#' && !inword) break;
        else if(c=='|'){ WFLUSH(); add_tok(PIPE,NULL); }
        else if(c=='<'){ WFLUSH(); add_tok(LT,NULL); }
        else if(c=='>'){ WFLUSH(); if(p[1]=='>'){ add_tok(GTGT,NULL); p++; } else add_tok(GT,NULL); }
        else if(c==';'){ WFLUSH(); add_tok(SEMI,NULL); }
        else if(c=='&'){ WFLUSH(); add_tok(AMP,NULL); }
        else WADD(c);
    }
    WFLUSH();
    return 0;
}

/* wildcard expansion for a single path component pattern in a directory */
static int match(const char *p, const char *s){
    if(!*p) return !*s;
    if(*p=='*'){ for(;;s++){ if(match(p+1,s)) return 1; if(!*s) return 0; } }
    if(*p=='?') return *s && match(p+1,s+1);
    return *p==*s && match(p+1,s+1);
}

struct cmd { char *argv[40]; int argc; char *in, *out; int append; };

static int expand_glob(struct cmd *c, const char *w){
    if(!strchr(w,'*') && !strchr(w,'?')) return 0;
    char dir[128]="", pat[64]; const char *sl=strrchr(w,'/');
    if(sl){ int dl=sl-w+1; memcpy(dir,w,dl); dir[dl]=0; strncpy(pat,sl+1,63); } else strncpy(pat,w,63);
    int fd=open(dir[0]?dir:".",O_RDONLY); if(fd<0) return 0;
    char *found[64]; int n=0; struct nx_dirent de[8]; int k;
    while((k=getdents(fd,de,sizeof de))>0) for(int i=0;i<k&&n<64;i++){
        if(de[i].name[0]=='.' && pat[0]!='.') continue;
        if(match(pat,de[i].name)){ char *s=malloc(strlen(dir)+strlen(de[i].name)+1); strcpy(s,dir); strcat(s,de[i].name); found[n++]=s; }
    }
    close(fd);
    if(!n) return 0;
    sort_strs(found,n);
    for(int i=0;i<n && c->argc<39;i++) c->argv[c->argc++]=found[i];
    return 1;
}

static void run_pipeline(struct cmd *cmds, int n, int bg){
    int prev=-1; int pids[8]; int np=0;
    for(int i=0;i<n;i++){
        int fds[2]={-1,-1};
        if(i<n-1 && pipe(fds)<0){ fprintf(2,"sh: pipe failed\n"); break; }
        int pid=fork();
        if(pid==0){
            setpgid(0, np?pids[0]:getpid());
            if(prev>=0){ dup2(prev,0); close(prev); }
            if(fds[1]>=0){ dup2(fds[1],1); close(fds[0]); close(fds[1]); }
            if(cmds[i].in){ int f=open(cmds[i].in,O_RDONLY); if(f<0){ fprintf(2,"sh: %s: no such file\n",cmds[i].in); exit(1);} dup2(f,0); close(f); }
            if(cmds[i].out){ int f=open(cmds[i].out,O_WRONLY|O_CREAT|(cmds[i].append?O_APPEND:O_TRUNC)); if(f<0){ fprintf(2,"sh: cannot open %s\n",cmds[i].out); exit(1);} dup2(f,1); close(f); }
            char path[160]; const char *a0=cmds[i].argv[0];
            static char *envp[40]; int ne=0; static char ebuf[40][140];
            for(int v=0;v<nvars && ne<39;v++){ snprintf(ebuf[ne],140,"%s=%s",vars[v][0],vars[v][1]); envp[ne]=ebuf[ne]; ne++; }
            envp[ne]=NULL;
            if(strchr(a0,'/')){ int r=execve_env(a0,cmds[i].argv,envp); fprintf(2,"sh: %s: %s\n",a0,r==-2?"not found":"cannot execute"); exit(126); }
            const char *pp=getvar("PATH"); if(!pp) pp="/bin";
            while(*pp){
                const char *e=strchr(pp,':'); int l=e?(int)(e-pp):(int)strlen(pp);
                snprintf(path,160,"%.*s/%s",l,pp,a0);
                int r=execve_env(path,cmds[i].argv,envp);
                if(r!=-2 && r!=-20) { fprintf(2,"sh: %s: cannot execute (%d)\n",a0,r); exit(126); }
                pp+=l; if(*pp==':') pp++;
            }
            fprintf(2,"sh: %s: command not found\n",a0); exit(127);
        }
        if(pid<0){ fprintf(2,"sh: fork failed\n"); break; }
        pids[np++]=pid; setpgid(pid,pids[0]);
        if(prev>=0) close(prev);
        if(fds[1]>=0){ close(fds[1]); prev=fds[0]; } else prev=-1;
    }
    if(prev>=0) close(prev);
    if(bg){ printf("[bg] %d\n",pids[np-1]); return; }
    if(is_tty && np) ioctl(0,0x7003,pids[0]);
    for(int i=0;i<np;i++){ int st=0; waitpid(pids[i],&st); if(i==np-1) last_status=wexit(st); }
    if(is_tty) ioctl(0,0x7003,0);
}

static int builtin(struct cmd *c){
    char **a=c->argv;
    if(!strcmp(a[0],"cd")){
        const char *d=c->argc>1?a[1]:"/root";
        if(chdir(d)<0){ fprintf(2,"cd: %s: no such directory\n",d); last_status=1; } else last_status=0; return 1;
    }
    if(!strcmp(a[0],"exit")) exit(c->argc>1?atoi(a[1]):last_status);
    if(!strcmp(a[0],"export")||!strcmp(a[0],"set")){
        for(int i=1;i<c->argc;i++){ char *eq=strchr(a[i],'='); if(eq){ *eq=0; setvar(a[i],eq+1); *eq='='; } }
        if(c->argc==1) for(int i=0;i<nvars;i++) printf("%s=%s\n",vars[i][0],vars[i][1]);
        last_status=0; return 1;
    }
    if(!strcmp(a[0],"history")){ for(int i=0;i<nhist;i++) printf("%3d  %s\n",i+1,hist[i]); last_status=0; return 1; }
    if(!strcmp(a[0],"help")){
        puts("Nex shell. builtins: cd exit export history help");
        puts("features: pipes |  redirects < > >>  ; &  $VAR  globs * ?  tab completion  history (up/down)");
        puts("commands: run `ls /bin` to list programs. Start the GUI with: startx");
        last_status=0; return 1;
    }
    return 0;
}

static void run_line(const char *line){
    if(tokenize(line)<0){ free_toks(); return; }
    int i=0;
    while(i<ntok){
        struct cmd cmds[8]; int nc=0; int bg=0;
        memset(cmds,0,sizeof cmds);
        int bad=0;
        while(i<ntok && toks[i].type!=SEMI && toks[i].type!=AMP){
            struct cmd *c=&cmds[nc];
            while(i<ntok && toks[i].type!=PIPE && toks[i].type!=SEMI && toks[i].type!=AMP){
                int t=toks[i].type;
                if(t==W){ if(!expand_glob(c,toks[i].s) && c->argc<39) c->argv[c->argc++]=toks[i].s; i++; }
                else { i++; if(i>=ntok||toks[i].type!=W){ fprintf(2,"sh: syntax error\n"); bad=1; break; }
                    if(t==LT) c->in=toks[i].s; else { c->out=toks[i].s; c->append=(t==GTGT); } i++; }
            }
            if(bad) break;
            if(i<ntok && toks[i].type==PIPE){ i++; if(nc<7) nc++; else { bad=1; break; } if(i>=ntok){ fprintf(2,"sh: syntax error\n"); bad=1; break; } }
            else break;
        }
        nc++;
        if(i<ntok && toks[i].type==AMP) bg=1;
        if(i<ntok && (toks[i].type==SEMI||toks[i].type==AMP)) i++;
        if(bad) break;
        if(cmds[0].argc==0 && nc==1) continue;
        /* variable assignment: NAME=value */
        if(nc==1 && cmds[0].argc==1 && strchr(cmds[0].argv[0],'=') && isalpha(cmds[0].argv[0][0])){
            char *eq=strchr(cmds[0].argv[0],'='); *eq=0; setvar(cmds[0].argv[0],eq+1); *eq='='; continue;
        }
        if(nc==1 && cmds[0].argc>0 && builtin(&cmds[0])) continue;
        run_pipeline(cmds,nc,bg);
    }
    free_toks();
}

int main(int argc, char **argv){
    is_tty=isatty(0);
    interactive=is_tty;
    int script=-1;
    for(int i=1;i<argc;i++){
        if(!strcmp(argv[i],"-i")) interactive=1;
        else if(argv[i][0]!='-') script=open(argv[i],O_RDONLY);
    }
    setvar("HOME","/root"); setvar("PATH","/bin:/sbin:/usr/bin:/usr/sbin"); setvar("TERM","linux"); setvar("USER","root"); setvar("SHELL","/bin/sh");
    if(script>=0){
        char *buf=malloc(65536); int n=read(script,buf,65535); buf[n>0?n:0]=0;
        for(char *p=buf;*p;){ char *e=strchr(p,'\n'); if(e) *e=0; run_line(p); if(!e) break; p=e+1; }
        return last_status;
    }
    char line[256];
    for(;;){
        int n=read_line(line,sizeof line);
        if(n<0) break;
        if(n==0) continue;
        if(nhist==0 || strcmp(hist[nhist-1],line)){
            if(nhist==MAXHIST){ free(hist[0]); memmove(hist,hist+1,sizeof(char*)*(MAXHIST-1)); nhist--; }
            hist[nhist++]=strcpy(malloc(n+1),line);
        }
        run_line(line);
    }
    return 0;
}
