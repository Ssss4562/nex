/* shadow(1)-style account tools for Nex: useradd, usermod, userdel, groupadd,
   groupmod, groupdel, chage. One binary, dispatched on argv[0], editing
   /etc/passwd, /etc/group and /etc/shadow in place via a temp file + rename.

   The Nex kernel does not carry file ownership (chown is a no-op), so the uid
   and gid written here are bookkeeping for the passwd/group databases, exactly
   what getpwnam(3), id(1) and ls -n read back. */
#define _GNU_SOURCE
#include <stdio.h>
#include <sys/wait.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>
#include <errno.h>
#include <ctype.h>
#include <stdarg.h>
#include <fcntl.h>
#include <dirent.h>
#include <sys/stat.h>
#include <sys/types.h>
#include <time.h>
#include <pwd.h>
#include <grp.h>

#define PASSWD "/etc/passwd"
#define SHADOW "/etc/shadow"
#define GROUP  "/etc/group"
#define DEFAULTS "/etc/default/useradd"
#define LOGINDEFS "/etc/login.defs"
#define SKEL   "/etc/skel"
#define MAILSPOOL "/var/mail"

static const char *prog = "useradd";
static int   opt_system;      /* -r: system account (no aging, low uid) */
static const char *opt_comment;   /* -c GECOS */

/* ---------- small file helpers ---------- */

struct buf { char *p; size_t n; };

static int read_file(const char *path, struct buf *b){
    b->p = NULL; b->n = 0;
    int fd = open(path, O_RDONLY);
    if (fd < 0) return -1;
    size_t cap = 4096, n = 0;
    char *p = malloc(cap);
    if (!p){ close(fd); return -1; }
    for (;;){
        if (n + 4096 > cap){ cap *= 2; char *np = realloc(p, cap); if (!np){ free(p); close(fd); return -1; } p = np; }
        ssize_t r = read(fd, p + n, 4096);
        if (r < 0){ if (errno == EINTR) continue; free(p); close(fd); return -1; }
        if (r == 0) break;
        n += (size_t)r;
    }
    close(fd);
    p[n] = 0;
    b->p = p; b->n = n;
    return 0;
}

static int write_atomic(const char *path, const char *data, size_t n, mode_t mode){
    char tmp[256];
    snprintf(tmp, sizeof tmp, "%s.tmp%ld", path, (long)getpid());
    int fd = open(tmp, O_WRONLY | O_CREAT | O_TRUNC, mode);
    if (fd < 0) return -1;
    size_t off = 0;
    while (off < n){
        ssize_t w = write(fd, data + off, n - off);
        if (w <= 0){ if (w < 0 && errno == EINTR) continue; close(fd); unlink(tmp); return -1; }
        off += (size_t)w;
    }
    fchmod(fd, mode);
    close(fd);
    if (rename(tmp, path) < 0){ unlink(tmp); return -1; }
    return 0;
}

/* line table: keeps the text as one block and an index of line starts */
struct lines { char *base; char **v; int n, cap; };

/* every entry is its own allocation: callers replace and free lines freely */
static void lines_load(const char *path, struct lines *L){
    struct buf b;
    memset(L, 0, sizeof *L);
    L->cap = 16; L->v = malloc(sizeof(char *) * (size_t)L->cap);
    if (read_file(path, &b) < 0){ free(L->v); L->cap = 0; return; }
    char *s = b.p;
    while (s && *s){
        char *nl = strchr(s, '\n');
        if (nl) *nl = 0;
        if (*s){
            if (L->n == L->cap){ L->cap *= 2; L->v = realloc(L->v, sizeof(char *) * (size_t)L->cap); }
            L->v[L->n++] = strdup(s);
        }
        if (!nl) break;
        s = nl + 1;
    }
    free(b.p);
}

static int lines_add(struct lines *L, const char *text){
    char *cp = strdup(text);
    if (L->n == L->cap){ L->cap *= 2; L->v = realloc(L->v, sizeof(char *) * (size_t)L->cap); }
    L->v[L->n++] = cp;
    return 0;
}

static int lines_del(struct lines *L, int idx){
    if (idx < 0 || idx >= L->n) return -1;
    memmove(&L->v[idx], &L->v[idx + 1], sizeof(char *) * (size_t)(L->n - idx - 1));
    L->n--;
    return 0;
}

static int lines_save(const char *path, struct lines *L, mode_t mode){
    size_t total = 1;
    for (int i = 0; i < L->n; i++) total += strlen(L->v[i]) + 1;
    char *out = malloc(total);
    if (!out) return -1;
    size_t o = 0;
    for (int i = 0; i < L->n; i++){
        size_t l = strlen(L->v[i]);
        memcpy(out + o, L->v[i], l); o += l;
        out[o++] = '\n';
    }
    int r = write_atomic(path, out, o, mode);
    free(out);
    return r;
}

/* nth colon-separated field of a line, as a freshly allocated string */
static char *field(const char *line, int idx){
    const char *s = line;
    for (int i = 0; i < idx; i++){
        s = strchr(s, ':');
        if (!s) return NULL;
        s++;
    }
    const char *e = strchr(s, ':');
    size_t n = e ? (size_t)(e - s) : strlen(s);
    char *out = malloc(n + 1);
    if (!out) return NULL;
    memcpy(out, s, n); out[n] = 0;
    return out;
}


/* shadow(5) writes an unset aging field as empty, not as -1 */
static void sfmt(char *out, size_t cap, long v){
    if (v < 0) snprintf(out, cap, "");
    else snprintf(out, cap, "%ld", v);
}

/* ---------- passwd / group / shadow records ---------- */

struct pwent {
    char *name, *pw, *gecos, *home, *shell;
    long uid, gid;
};

static int pw_parse(const char *line, struct pwent *e){
    memset(e, 0, sizeof *e);
    e->name = field(line, 0); e->pw = field(line, 1); e->gecos = field(line, 4);
    e->home = field(line, 5); e->shell = field(line, 6);
    char *u = field(line, 2), *g = field(line, 3);
    if (!e->name || !u || !g){ free(u); free(g); return -1; }
    e->uid = strtol(u, NULL, 10);
    e->gid = strtol(g, NULL, 10);
    free(u); free(g);
    return 0;
}

static void pw_free(struct pwent *e){
    free(e->name); free(e->pw); free(e->gecos); free(e->home); free(e->shell);
}

struct grent { char *name, *pw, *mem; long gid; };

static int gr_parse(const char *line, struct grent *e){
    memset(e, 0, sizeof *e);
    e->name = field(line, 0); e->pw = field(line, 1); e->mem = field(line, 3);
    char *g = field(line, 2);
    if (!e->name || !g){ free(g); return -1; }
    e->gid = strtol(g, NULL, 10);
    free(g);
    return 0;
}

static void gr_free(struct grent *e){ free(e->name); free(e->pw); free(e->mem); }

struct spent { char *name, *hash; long lastchg, min, max, warn, inactive, expire; };

static int sp_parse(const char *line, struct spent *e){
    memset(e, 0, sizeof *e);
    e->name = field(line, 0); e->hash = field(line, 1);
    char *f[7];
    for (int i = 0; i < 7; i++) f[i] = field(line, i + 2);
    if (!e->name || !e->hash){ for (int i = 0; i < 7; i++) free(f[i]); return -1; }
    e->lastchg  = f[0] && *f[0] ? strtol(f[0], NULL, 10) : 0;
    e->min      = f[1] && *f[1] ? strtol(f[1], NULL, 10) : -1;
    e->max      = f[2] && *f[2] ? strtol(f[2], NULL, 10) : -1;
    e->warn     = f[3] && *f[3] ? strtol(f[3], NULL, 10) : -1;
    e->inactive = f[4] && *f[4] ? strtol(f[4], NULL, 10) : -1;
    e->expire   = f[5] && *f[5] ? strtol(f[5], NULL, 10) : -1;
    for (int i = 0; i < 7; i++) free(f[i]);
    return 0;
}

static void sp_free(struct spent *e){ free(e->name); free(e->hash); }

/* ---------- lookups ---------- */

static int pw_find(struct lines *P, const char *name, int *idx, struct pwent *e){
    for (int i = 0; i < P->n; i++){
        struct pwent t;
        if (pw_parse(P->v[i], &t) < 0) continue;
        int hit = !strcmp(t.name, name);
        if (hit){ if (idx) *idx = i; if (e) *e = t; else pw_free(&t); return 1; }
        pw_free(&t);
    }
    return 0;
}

static int gr_find(struct lines *G, const char *name, int *idx, struct grent *e){
    for (int i = 0; i < G->n; i++){
        struct grent t;
        if (gr_parse(G->v[i], &t) < 0) continue;
        int hit = !strcmp(t.name, name);
        if (hit){ if (idx) *idx = i; if (e) *e = t; else gr_free(&t); return 1; }
        gr_free(&t);
    }
    return 0;
}

static int sp_find(struct lines *S, const char *name, int *idx){
    for (int i = 0; i < S->n; i++){
        struct spent t;
        if (sp_parse(S->v[i], &t) < 0) continue;
        int hit = !strcmp(t.name, name);
        sp_free(&t);
        if (hit){ if (idx) *idx = i; return 1; }
    }
    return 0;
}

static int uid_used(struct lines *P, long uid){
    for (int i = 0; i < P->n; i++){
        struct pwent t;
        if (pw_parse(P->v[i], &t) < 0) continue;
        int hit = t.uid == uid;
        pw_free(&t);
        if (hit) return 1;
    }
    return 0;
}

static int gid_used(struct lines *G, long gid){
    for (int i = 0; i < G->n; i++){
        struct grent t;
        if (gr_parse(G->v[i], &t) < 0) continue;
        int hit = t.gid == gid;
        gr_free(&t);
        if (hit) return 1;
    }
    return 0;
}

/* ---------- config files ---------- */

static long cfg_get(const char *path, const char *key, long dflt){
    struct buf b;
    if (read_file(path, &b) < 0) return dflt;
    long v = dflt;
    for (char *s = b.p; s && *s; ){
        char *nl = strchr(s, '\n'); if (nl) *nl = 0;
        char *p = s; while (*p == ' ' || *p == '\t') p++;
        if (*p && *p != '#' && !strncmp(p, key, strlen(key))){
            char *eq = strchr(p, '=');
            if (eq){
                char *val = eq + 1;
                while (*val == ' ' || *val == '\t' || *val == '"') val++;
                v = strtol(val, NULL, 10);
            }
        }
        if (!nl) break;
        s = nl + 1;
    }
    free(b.p);
    return v;
}

static char *cfg_str(const char *path, const char *key, const char *dflt){
    struct buf b;
    if (read_file(path, &b) < 0) return strdup(dflt);
    char *out = NULL;
    for (char *s = b.p; s && *s; ){
        char *nl = strchr(s, '\n'); if (nl) *nl = 0;
        char *p = s; while (*p == ' ' || *p == '\t') p++;
        if (*p && *p != '#' && !strncmp(p, key, strlen(key))){
            char *eq = strchr(p, '=');
            if (eq){
                char *val = eq + 1;
                while (*val == ' ' || *val == '\t' || *val == '"') val++;
                size_t l = strlen(val);
                while (l && (val[l-1] == '"' || val[l-1] == ' ')) val[--l] = 0;
                out = strdup(val);
            }
        }
        if (!nl) break;
        s = nl + 1;
    }
    free(b.p);
    return out ? out : strdup(dflt);
}

static long next_uid(struct lines *P, int system){
    long lo = system ? cfg_get(LOGINDEFS, "SYS_UID_MIN", 100)  : cfg_get(LOGINDEFS, "UID_MIN", 1000);
    long hi = system ? cfg_get(LOGINDEFS, "SYS_UID_MAX", 999)  : cfg_get(LOGINDEFS, "UID_MAX", 60000);
    long best = lo;
    for (long u = lo; u <= hi; u++) if (!uid_used(P, u)) { best = u; break; }
    return best;
}

static long next_gid(struct lines *G, int system){
    long lo = system ? cfg_get(LOGINDEFS, "SYS_GID_MIN", 100) : cfg_get(LOGINDEFS, "GID_MIN", 1000);
    long hi = system ? cfg_get(LOGINDEFS, "SYS_GID_MAX", 999) : cfg_get(LOGINDEFS, "GID_MAX", 60000);
    long best = lo;
    for (long g = lo; g <= hi; g++) if (!gid_used(G, g)) { best = g; break; }
    return best;
}

/* ---------- filesystem bits ---------- */

static int mkdir_p(const char *path, mode_t mode){
    char tmp[512];
    snprintf(tmp, sizeof tmp, "%s", path);
    for (char *p = tmp + 1; *p; p++){
        if (*p != '/') continue;
        *p = 0;
        if (mkdir(tmp, mode) < 0 && errno != EEXIST) return -1;
        *p = '/';
    }
    if (mkdir(tmp, mode) < 0 && errno != EEXIST) return -1;
    return 0;
}

static int copy_file(const char *src, const char *dst){
    int in = open(src, O_RDONLY);
    if (in < 0) return -1;
    struct stat st;
    if (fstat(in, &st) < 0){ close(in); return -1; }
    int out = open(dst, O_WRONLY | O_CREAT | O_TRUNC, st.st_mode & 07777);
    if (out < 0){ close(in); return -1; }
    char b[8192];
    for (;;){
        ssize_t r = read(in, b, sizeof b);
        if (r < 0){ if (errno == EINTR) continue; close(in); close(out); return -1; }
        if (r == 0) break;
        ssize_t off = 0;
        while (off < r){ ssize_t w = write(out, b + off, (size_t)(r - off)); if (w <= 0) break; off += w; }
    }
    close(in); close(out);
    return 0;
}

/* copy /etc/skel into a new home, depth-first, one level of nesting is plenty
   but the recursion costs nothing */
static void skel_populate(const char *skel, const char *home){
    DIR *d = opendir(skel);
    if (!d) return;
    struct dirent *de;
    while ((de = readdir(d))){
        if (!strcmp(de->d_name, ".") || !strcmp(de->d_name, "..")) continue;
        char s[512], t[512];
        snprintf(s, sizeof s, "%s/%s", skel, de->d_name);
        snprintf(t, sizeof t, "%s/%s", home, de->d_name);
        struct stat st;
        if (stat(s, &st) < 0) continue;
        if (S_ISDIR(st.st_mode)){ mkdir_p(t, st.st_mode & 07777); skel_populate(s, t); }
        else if (S_ISREG(st.st_mode)) copy_file(s, t);
    }
    closedir(d);
}

static void die(const char *fmt, ...){
    va_list ap;
    fprintf(stderr, "%s: ", prog);
    va_start(ap, fmt);
    vfprintf(stderr, fmt, ap);
    va_end(ap);
    fputc('\n', stderr);
    exit(1);
}

/* ---------- group membership editing ---------- */

/* rewrite the member list of group `gname` in struct lines *G */
static void group_set_members(struct lines *G, const char *gname, char **list, int nlist){
    int idx;
    struct grent e;
    if (!gr_find(G, gname, &idx, &e)) return;
    size_t cap = 64;
    for (int i = 0; i < nlist; i++) cap += strlen(list[i]) + 1;
    char *mem = calloc(1, cap);
    for (int i = 0; i < nlist; i++){
        if (i) strcat(mem, ",");
        strcat(mem, list[i]);
    }
    char *line = malloc(strlen(e.name) + strlen(e.pw) + strlen(mem) + 64);
    sprintf(line, "%s:%s:%ld:%s", e.name, e.pw, e.gid, mem);
    free(G->v[idx]);
    G->v[idx] = line;
    free(mem);
    gr_free(&e);
}

/* split a comma list into an array (caller frees) */
static int split_list(const char *s, char ***out){
    *out = NULL;
    if (!s || !*s) return 0;
    int cap = 8, n = 0;
    char **v = malloc(sizeof(char *) * (size_t)cap);
    const char *p = s;
    while (*p){
        const char *c = strchr(p, ',');
        size_t l = c ? (size_t)(c - p) : strlen(p);
        if (l){
            if (n == cap){ cap *= 2; v = realloc(v, sizeof(char *) * (size_t)cap); }
            char *x = malloc(l + 1); memcpy(x, p, l); x[l] = 0;
            v[n++] = x;
        }
        if (!c) break;
        p = c + 1;
    }
    *out = v;
    return n;
}

static int list_has(char **v, int n, const char *x){
    for (int i = 0; i < n; i++) if (!strcmp(v[i], x)) return 1;
    return 0;
}

/* ---------- useradd ---------- */

static int cmd_useradd(int argc, char **argv){
    long uid = -1, gid = -1, inactive = -1, expire = -1;
    const char *group = NULL, *groups = NULL, *home = NULL, *shell = NULL, *hash = NULL;
    int create_home = -1, make_group = -1;
    int c;
    opterr = 0;
    while ((c = getopt(argc, argv, "ru:g:G:d:s:c:p:e:f:mMNk:oU")) != -1){
        switch (c){
        case 'u': uid = strtol(optarg, NULL, 10); break;
        case 'g': group = optarg; break;
        case 'G': groups = optarg; break;
        case 'd': home = optarg; break;
        case 's': shell = optarg; break;
        case 'c': opt_comment = optarg; break;
        case 'p': hash = optarg; break;
        case 'e': expire = strtol(optarg, NULL, 10); break;
        case 'f': inactive = strtol(optarg, NULL, 10); break;
        case 'm': create_home = 1; break;
        case 'M': create_home = 0; break;
        case 'N': make_group = 0; break;
        case 'U': make_group = 1; break;
        case 'r': opt_system = 1; break;
        case 'o': break;              /* non-unique uid allowed: we only warn */
        case 'k': break;              /* skel override handled below */
        case 'D': {
            printf("GROUP=%ld\nHOME=%s\nSHELL=%s\nSKEL=%s\nCREATE_MAIL_SPOOL=no\n",
                   cfg_get(DEFAULTS, "GROUP", 100),
                   cfg_str(DEFAULTS, "HOME", "/home"),
                   cfg_str(DEFAULTS, "SHELL", "/bin/sh"),
                   cfg_str(DEFAULTS, "SKEL", SKEL));
            return 0;
        }
        default: die("invalid option -- '%c'", optopt);
        }
    }
    if (optind >= argc) die("missing user name");
    const char *name = argv[optind];

    if (!name[0] || strlen(name) > 31) die("invalid user name '%s'", name);
    for (const char *p = name; *p; p++)
        if (!isalnum((unsigned char)*p) && *p != '_' && *p != '-' && *p != '.')
            die("invalid user name '%s'", name);

    struct lines P, G, S;
    lines_load(PASSWD, &P); lines_load(GROUP, &G); lines_load(SHADOW, &S);

    if (pw_find(&P, name, NULL, NULL)) die("user '%s' already exists", name);

    if (uid < 0) uid = next_uid(&P, opt_system);
    else if (uid_used(&P, uid)) die("UID %ld is not unique", uid);

    /* primary group: -g name|gid, else a user private group with the same name */
    char gname[64];
    if (group){
        struct grent ge;
        if (gr_find(&G, group, NULL, &ge)){ gid = ge.gid; snprintf(gname, sizeof gname, "%s", ge.name); gr_free(&ge); }
        else {
            char *end; long g = strtol(group, &end, 10);
            if (*end) die("group '%s' does not exist", group);
            int found = 0;
            for (int i = 0; i < G.n; i++){
                struct grent t; if (gr_parse(G.v[i], &t) < 0) continue;
                if (t.gid == g){ gid = g; snprintf(gname, sizeof gname, "%s", t.name); found = 1; gr_free(&t); break; }
                gr_free(&t);
            }
            if (!found) die("group '%s' does not exist", group);
        }
    } else {
        if (make_group < 0) make_group = cfg_get(LOGINDEFS, "USERGROUPS_ENAB", 1) != 0;
        if (make_group){
            /* a group with this name may already exist and be free to reuse */
            struct grent ge;
            if (gr_find(&G, name, NULL, &ge)){ gid = ge.gid; gr_free(&ge); }
            else {
                gid = next_gid(&G, opt_system);
                char line[128];
                snprintf(line, sizeof line, "%s:x:%ld:", name, gid);
                lines_add(&G, line);
            }
            snprintf(gname, sizeof gname, "%s", name);
        } else {
            gid = cfg_get(DEFAULTS, "GROUP", 100);
            snprintf(gname, sizeof gname, "nogroup");
            for (int i = 0; i < G.n; i++){
                struct grent t; if (gr_parse(G.v[i], &t) < 0) continue;
                if (t.gid == gid){ snprintf(gname, sizeof gname, "%s", t.name); gr_free(&t); break; }
                gr_free(&t);
            }
        }
    }

    char homebuf[256];
    if (!home){
        char *hbase = cfg_str(DEFAULTS, "HOME", "/home");
        snprintf(homebuf, sizeof homebuf, "%s/%s", hbase, name);
        free(hbase);
        home = homebuf;
    }
    if (!shell) shell = cfg_str(DEFAULTS, "SHELL", "/bin/sh");
    if (!opt_comment) opt_comment = "";

    char line[1024];
    snprintf(line, sizeof line, "%s:x:%ld:%ld:%s:%s:%s", name, uid, gid, opt_comment, home, shell);
    lines_add(&P, line);

    /* shadow entry: -p hash wins, otherwise locked until passwd(1) runs */
    char shline[512];
    long today = (long)(time(NULL) / 86400);
    if (!hash) hash = "!";
    long min = cfg_get(LOGINDEFS, "PASS_MIN_DAYS", opt_system ? 0 : 0);
    long max = cfg_get(LOGINDEFS, "PASS_MAX_DAYS", opt_system ? 99999 : 99999);
    long warn = cfg_get(LOGINDEFS, "PASS_WARN_AGE", 7);
    char f_ina[16], f_exp[16];
    sfmt(f_ina, sizeof f_ina, inactive); sfmt(f_exp, sizeof f_exp, expire);
    snprintf(shline, sizeof shline, "%s:%s:%ld:%ld:%ld:%ld:%s:%s:",
             name, hash, today, min, max, warn, f_ina, f_exp);
    if (sp_find(&S, name, NULL)) { /* impossible: user was just checked */ }
    else lines_add(&S, shline);

    /* supplementary groups */
    if (groups){
        char **gl; int gn = split_list(groups, &gl);
        for (int i = 0; i < gn; i++){
            struct grent ge;
            if (!gr_find(&G, gl[i], NULL, &ge)) die("group '%s' does not exist", gl[i]);
            char **ml; int mn = split_list(ge.mem, &ml);
            if (!list_has(ml, mn, name)){
                char **nl = malloc(sizeof(char *) * (size_t)(mn + 1));
                for (int k = 0; k < mn; k++) nl[k] = ml[k];
                nl[mn] = (char *)name;
                group_set_members(&G, gl[i], nl, mn + 1);
                free(nl);
                for (int k = 0; k < mn; k++) free(ml[k]);
            } else for (int k = 0; k < mn; k++) free(ml[k]);
            free(ml); gr_free(&ge);
        }
        for (int i = 0; i < gn; i++) free(gl[i]);
        free(gl);
    }

    if (create_home < 0) create_home = cfg_get(DEFAULTS, "CREATE_HOME", 1) != 0;
    if (create_home){
        if (mkdir_p(home, opt_system ? 0750 : 0755) < 0) die("cannot create directory '%s': %s", home, strerror(errno));
        skel_populate(SKEL, home);
        if (chown(home, (uid_t)uid, (gid_t)gid) < 0 && errno != 0) { /* kernel has no ownership; ignore */ }
    }
    if (cfg_get(DEFAULTS, "CREATE_MAIL_SPOOL", 0)){
        mkdir_p(MAILSPOOL, 0775);
        char mp[320]; snprintf(mp, sizeof mp, "%s/%s", MAILSPOOL, name);
        int fd = open(mp, O_WRONLY | O_CREAT, 0660); if (fd >= 0) close(fd);
    }

    if (lines_save(PASSWD, &P, 0644) < 0) die("cannot write %s: %s", PASSWD, strerror(errno));
    if (lines_save(GROUP, &G, 0644) < 0) die("cannot write %s: %s", GROUP, strerror(errno));
    if (lines_save(SHADOW, &S, 0600) < 0) die("cannot write %s: %s", SHADOW, strerror(errno));
    if (!strcmp(hash, "!") || !*hash)
        fprintf(stderr, "%s: password for '%s' is locked; set one with 'passwd %s'\n", prog, name, name);
    printf("user '%s' added: uid=%ld gid=%ld (%s) home=%s shell=%s\n", name, uid, gid, gname, home, shell);
    return 0;
}

/* ---------- usermod ---------- */

static int cmd_usermod(int argc, char **argv){
    const char *newuid_s = NULL, *newgid_s = NULL, *groups = NULL, *newhome = NULL;
    const char *newshell = NULL, *newcomment = NULL, *newname = NULL;
    long expire = -2, inactive = -2;
    int append = 0, move_home = 0, lock = 0, unlock = 0;
    int c;
    opterr = 0;
    while ((c = getopt(argc, argv, "u:g:G:d:s:c:l:e:f:aLUm")) != -1){
        switch (c){
        case 'u': newuid_s = optarg; break;
        case 'g': newgid_s = optarg; break;
        case 'G': groups = optarg; break;
        case 'd': newhome = optarg; break;
        case 's': newshell = optarg; break;
        case 'c': newcomment = optarg; break;
        case 'l': newname = optarg; break;
        case 'e': expire = strtol(optarg, NULL, 10); break;
        case 'f': inactive = strtol(optarg, NULL, 10); break;
        case 'a': append = 1; break;
        case 'L': lock = 1; break;
        case 'U': unlock = 1; break;
        case 'm': move_home = 1; break;
        default: die("invalid option -- '%c'", optopt);
        }
    }
    if (optind >= argc) die("missing user name");
    const char *name = argv[optind];

    struct lines P, G, S;
    lines_load(PASSWD, &P); lines_load(GROUP, &G); lines_load(SHADOW, &S);

    int pidx; struct pwent pe;
    if (!pw_find(&P, name, &pidx, &pe)) die("user '%s' does not exist", name);

    if (newuid_s){
        long u = strtol(newuid_s, NULL, 10);
        if (uid_used(&P, u) && u != pe.uid) die("UID %ld already in use", u);
        pe.uid = u;
    }
    if (newgid_s){
        struct grent ge;
        if (gr_find(&G, newgid_s, NULL, &ge)){ pe.gid = ge.gid; gr_free(&ge); }
        else {
            char *end; long g = strtol(newgid_s, &end, 10);
            if (*end) die("group '%s' does not exist", newgid_s);
            if (!gid_used(&G, g)) die("GID %ld does not exist", g);
            pe.gid = g;
        }
    }
    if (opt_comment || newcomment) { free(pe.gecos); pe.gecos = strdup(newcomment); }
    if (newhome){
        if (move_home){
            if (rename(pe.home, newhome) < 0 && errno != ENOENT)
                fprintf(stderr, "%s: cannot move '%s' to '%s': %s\n", prog, pe.home, newhome, strerror(errno));
        }
        free(pe.home); pe.home = strdup(newhome);
    }
    if (newshell){ free(pe.shell); pe.shell = strdup(newshell); }
    if (newname){
        if (pw_find(&P, newname, NULL, NULL)) die("user '%s' already exists", newname);
        free(pe.name); pe.name = strdup(newname);
    }

    char line[1024];
    snprintf(line, sizeof line, "%s:%s:%ld:%ld:%s:%s:%s", pe.name, pe.pw ? pe.pw : "x",
             pe.uid, pe.gid, pe.gecos ? pe.gecos : "", pe.home ? pe.home : "", pe.shell ? pe.shell : "");
    free(P.v[pidx]);
    P.v[pidx] = strdup(line);

    /* supplementary groups: -G replaces, -aG appends, dropping the user first */
    if (groups){
        for (int i = 0; i < G.n; i++){
            struct grent ge; if (gr_parse(G.v[i], &ge) < 0) continue;
            char **ml; int mn = split_list(ge.mem, &ml);
            int has = list_has(ml, mn, name);
            if (has && !append){
                /* every entry stays owned by ml and is freed once, below */
                char **nl = malloc(sizeof(char *) * (size_t)(mn ? mn : 1));
                int k2 = 0;
                for (int k = 0; k < mn; k++)
                    if (strcmp(ml[k], name)) nl[k2++] = ml[k];
                group_set_members(&G, ge.name, nl, k2);
                free(nl);
            }
            for (int k = 0; k < mn; k++) free(ml[k]);
            free(ml); gr_free(&ge);
        }
        char **gl; int gn = split_list(groups, &gl);
        for (int i = 0; i < gn; i++){
            struct grent ge;
            if (!gr_find(&G, gl[i], NULL, &ge)) die("group '%s' does not exist", gl[i]);
            char **ml; int mn = split_list(ge.mem, &ml);
            if (!list_has(ml, mn, pe.name)){
                char **nl = malloc(sizeof(char *) * (size_t)(mn + 1));
                for (int k = 0; k < mn; k++) nl[k] = ml[k];
                nl[mn] = pe.name;
                group_set_members(&G, gl[i], nl, mn + 1);
                free(nl);
                for (int k = 0; k < mn; k++) free(ml[k]);
            } else for (int k = 0; k < mn; k++) free(ml[k]);
            free(ml); gr_free(&ge);
        }
        for (int i = 0; i < gn; i++) free(gl[i]);
        free(gl);
    }

    /* rename the group of the same name when the login is renamed */
    if (newname){
        int gidx; struct grent ge;
        if (gr_find(&G, name, &gidx, &ge)){
            char *l2 = malloc(strlen(newname) + strlen(ge.pw) + strlen(ge.mem) + 64);
            sprintf(l2, "%s:%s:%ld:%s", newname, ge.pw, ge.gid, ge.mem ? ge.mem : "");
            free(G.v[gidx]); G.v[gidx] = l2;
            gr_free(&ge);
        }
    }

    /* shadow aging + lock state */
    int sidx;
    if (sp_find(&S, name, &sidx)){
        struct spent se;
        sp_parse(S.v[sidx], &se);
        char *h = strdup(se.hash);
        if (lock && h[0] != '!'){
            char *nh = malloc(strlen(h) + 2); sprintf(nh, "!%s", h); free(h); h = nh;
        }
        if (unlock && h[0] == '!'){ memmove(h, h + 1, strlen(h)); }
        if (expire != -2) se.expire = expire;
        if (inactive != -2) se.inactive = inactive;
        char f_min[16], f_max[16], f_warn[16], f_ina[16], f_exp[16], sl[512];
        sfmt(f_min, sizeof f_min, se.min); sfmt(f_max, sizeof f_max, se.max);
        sfmt(f_warn, sizeof f_warn, se.warn); sfmt(f_ina, sizeof f_ina, se.inactive);
        sfmt(f_exp, sizeof f_exp, se.expire);
        snprintf(sl, sizeof sl, "%s:%s:%ld:%s:%s:%s:%s:%s:",
                 se.name, h, se.lastchg, f_min, f_max, f_warn, f_ina, f_exp);
        free(S.v[sidx]); S.v[sidx] = strdup(sl);
        free(h); sp_free(&se);
    }

    if (lines_save(PASSWD, &P, 0644) < 0) die("cannot write %s: %s", PASSWD, strerror(errno));
    if (lines_save(GROUP, &G, 0644) < 0) die("cannot write %s: %s", GROUP, strerror(errno));
    if (lines_save(SHADOW, &S, 0600) < 0) die("cannot write %s: %s", SHADOW, strerror(errno));
    printf("user '%s' modified\n", pe.name);
    return 0;
}

/* ---------- userdel ---------- */

static int cmd_userdel(int argc, char **argv){
    int remove_home = 0, c;
    opterr = 0;
    while ((c = getopt(argc, argv, "rf")) != -1){
        if (c == 'r') remove_home = 1;
        else if (c == 'f') { /* force: same as default here */ }
        else die("invalid option -- '%c'", optopt);
    }
    if (optind >= argc) die("missing user name");
    const char *name = argv[optind];

    struct lines P, G, S;
    lines_load(PASSWD, &P); lines_load(GROUP, &G); lines_load(SHADOW, &S);

    int pidx; struct pwent pe;
    if (!pw_find(&P, name, &pidx, &pe)) die("user '%s' does not exist", name);

    /* drop from every supplementary group */
    for (int i = 0; i < G.n; i++){
        struct grent ge; if (gr_parse(G.v[i], &ge) < 0) continue;
        char **ml; int mn = split_list(ge.mem, &ml);
        if (list_has(ml, mn, name)){
            char **nl = malloc(sizeof(char *) * (size_t)mn);
            int k2 = 0;
            for (int k = 0; k < mn; k++){
                if (!strcmp(ml[k], name)){ free(ml[k]); continue; }
                nl[k2++] = ml[k];
            }
            group_set_members(&G, ge.name, nl, k2);
            free(nl);
            mn = k2;
        }
        for (int k = 0; k < mn; k++) free(ml[k]);
        free(ml); gr_free(&ge);
    }

    if (remove_home && pe.home){
        /* Refuse anything that is not a directory below a top-level directory (never /, /etc, /usr, /home itself ...) and run rm
           directly: the home path comes from /etc/passwd and must never reach a shell. */
        const char *h=pe.home; int depth=0; for (const char *c=h;*c;c++) if (*c=='/' && c[1] && c[1]!='/') depth++;
        if (h[0]!='/' || depth<2 || strstr(h,"..")){
            fprintf(stderr, "%s: refusing to remove unsafe home directory '%s'\n", prog, h);
        } else {
            pid_t cp=fork();
            if (cp==0){ execl("/bin/rm","rm","-rf","--",h,(char*)NULL); _exit(127); }
            int st=0; if (cp<0 || waitpid(cp,&st,0)<0 || !WIFEXITED(st) || WEXITSTATUS(st)!=0) fprintf(stderr, "%s: could not remove '%s'\n", prog, h);
        }
    }

    lines_del(&P, pidx);
    int sidx;
    if (sp_find(&S, name, &sidx)) lines_del(&S, sidx);

    if (lines_save(PASSWD, &P, 0644) < 0) die("cannot write %s: %s", PASSWD, strerror(errno));
    if (lines_save(GROUP, &G, 0644) < 0) die("cannot write %s: %s", GROUP, strerror(errno));
    if (lines_save(SHADOW, &S, 0600) < 0) die("cannot write %s: %s", SHADOW, strerror(errno));
    printf("user '%s' removed\n", name);
    return 0;
}

/* ---------- groupadd / groupmod / groupdel ---------- */

static int cmd_groupadd(int argc, char **argv){
    long gid = -1; int c, system = 0, force = 0;
    opterr = 0;
    while ((c = getopt(argc, argv, "g:rf")) != -1){
        if (c == 'g') gid = strtol(optarg, NULL, 10);
        else if (c == 'r') system = 1;
        else if (c == 'f') force = 1;
        else die("invalid option -- '%c'", optopt);
    }
    if (optind >= argc) die("missing group name");
    const char *name = argv[optind];

    struct lines G; lines_load(GROUP, &G);
    if (gr_find(&G, name, NULL, NULL)){
        if (force) return 0;
        die("group '%s' already exists", name);
    }
    if (gid < 0) gid = next_gid(&G, system);
    else if (gid_used(&G, gid) && !force) die("GID %ld already in use", gid);

    char line[128];
    snprintf(line, sizeof line, "%s:x:%ld:", name, gid);
    lines_add(&G, line);
    if (lines_save(GROUP, &G, 0644) < 0) die("cannot write %s: %s", GROUP, strerror(errno));
    printf("group '%s' added: gid=%ld\n", name, gid);
    return 0;
}

static int cmd_groupmod(int argc, char **argv){
    const char *newgid_s = NULL, *newname = NULL;
    int c;
    opterr = 0;
    while ((c = getopt(argc, argv, "g:n:")) != -1){
        if (c == 'g') newgid_s = optarg;
        else if (c == 'n') newname = optarg;
        else die("invalid option -- '%c'", optopt);
    }
    if (optind >= argc) die("missing group name");
    const char *name = argv[optind];

    struct lines G; lines_load(GROUP, &G);
    int idx; struct grent ge;
    if (!gr_find(&G, name, &idx, &ge)) die("group '%s' does not exist", name);
    if (newgid_s){
        long g = strtol(newgid_s, NULL, 10);
        if (gid_used(&G, g) && g != ge.gid) die("GID %ld already in use", g);
        ge.gid = g;
    }
    if (newname){
        if (gr_find(&G, newname, NULL, NULL)) die("group '%s' already exists", newname);
        free(ge.name); ge.name = strdup(newname);
    }
    char *line = malloc(strlen(ge.name) + strlen(ge.pw) + strlen(ge.mem) + 64);
    sprintf(line, "%s:%s:%ld:%s", ge.name, ge.pw, ge.gid, ge.mem ? ge.mem : "");
    free(G.v[idx]); G.v[idx] = line;
    if (lines_save(GROUP, &G, 0644) < 0) die("cannot write %s: %s", GROUP, strerror(errno));
    printf("group '%s' modified\n", ge.name);
    gr_free(&ge);
    return 0;
}

static int cmd_groupdel(int argc, char **argv){
    (void)argc; (void)argv;
    if (optind >= argc) die("missing group name");
    const char *name = argv[optind];
    struct lines G; lines_load(GROUP, &G);
    int idx; struct grent ge;
    if (!gr_find(&G, name, &idx, &ge)) die("group '%s' does not exist", name);
    int still_used = 0;
    struct lines P; lines_load(PASSWD, &P);
    for (int i = 0; i < P.n; i++){
        struct pwent pe;
        if (pw_parse(P.v[i], &pe) < 0) continue;
        if (pe.gid == ge.gid) still_used = 1;
        pw_free(&pe);
    }
    if (still_used) die("cannot remove the primary group of an existing user");
    lines_del(&G, idx);
    if (lines_save(GROUP, &G, 0644) < 0) die("cannot write %s: %s", GROUP, strerror(errno));
    printf("group '%s' removed\n", name);
    gr_free(&ge);
    return 0;
}

/* ---------- chage ---------- */

static int cmd_chage(int argc, char **argv){
    long min = -2, max = -2, warn = -2, inactive = -2, expire = -2, lastchg = -2;
    int list = 0, c;
    opterr = 0;
    while ((c = getopt(argc, argv, "m:M:W:I:E:d:l")) != -1){
        switch (c){
        case 'm': min = strtol(optarg, NULL, 10); break;
        case 'M': max = strtol(optarg, NULL, 10); break;
        case 'W': warn = strtol(optarg, NULL, 10); break;
        case 'I': inactive = strtol(optarg, NULL, 10); break;
        case 'E': expire = optarg[0] == '-' ? -1 : strtol(optarg, NULL, 10); break;
        case 'd': lastchg = strtol(optarg, NULL, 10); break;
        case 'l': list = 1; break;
        default: die("invalid option -- '%c'", optopt);
        }
    }
    if (optind >= argc) die("missing user name");
    const char *name = argv[optind];

    struct lines S; lines_load(SHADOW, &S);
    int idx;
    if (!sp_find(&S, name, &idx)) die("user '%s' does not exist in %s", name, SHADOW);
    struct spent se; sp_parse(S.v[idx], &se);

    if (list){
        printf("Last password change\t\t\t\t\t: never\n");
        printf("Password expires\t\t\t\t\t: %s\n", se.max > 0 ? "set" : "never");
        printf("Password inactive\t\t\t\t\t: %s\n", se.inactive > 0 ? "set" : "never");
        printf("Account expires\t\t\t\t\t\t: %s\n", se.expire > 0 ? "set" : "never");
        printf("Minimum number of days between password change\t\t: %ld\n", se.min);
        printf("Maximum number of days between password change\t\t: %ld\n", se.max);
        printf("Number of days of warning before password expires\t: %ld\n", se.warn);
        sp_free(&se);
        return 0;
    }
    if (min != -2) se.min = min;
    if (max != -2) se.max = max;
    if (warn != -2) se.warn = warn;
    if (inactive != -2) se.inactive = inactive;
    if (expire != -2) se.expire = expire;
    if (lastchg != -2) se.lastchg = lastchg;
    char f_min[16], f_max[16], f_warn[16], f_ina[16], f_exp[16], sl[512];
    sfmt(f_min, sizeof f_min, se.min); sfmt(f_max, sizeof f_max, se.max);
    sfmt(f_warn, sizeof f_warn, se.warn); sfmt(f_ina, sizeof f_ina, se.inactive);
    sfmt(f_exp, sizeof f_exp, se.expire);
    snprintf(sl, sizeof sl, "%s:%s:%ld:%s:%s:%s:%s:%s:",
             se.name, se.hash, se.lastchg, f_min, f_max, f_warn, f_ina, f_exp);
    free(S.v[idx]); S.v[idx] = strdup(sl);
    if (lines_save(SHADOW, &S, 0600) < 0) die("cannot write %s: %s", SHADOW, strerror(errno));
    printf("aging information changed for '%s'\n", name);
    sp_free(&se);
    return 0;
}

/* ---------- dispatch ---------- */

int main(int argc, char **argv){
    const char *base = strrchr(argv[0], '/');
    base = base ? base + 1 : argv[0];
    prog = base;

    if (!strcmp(base, "useradd"))  return cmd_useradd(argc, argv);
    if (!strcmp(base, "usermod"))  return cmd_usermod(argc, argv);
    if (!strcmp(base, "userdel"))  return cmd_userdel(argc, argv);
    if (!strcmp(base, "groupadd")) return cmd_groupadd(argc, argv);
    if (!strcmp(base, "groupmod")) return cmd_groupmod(argc, argv);
    if (!strcmp(base, "groupdel")) return cmd_groupdel(argc, argv);
    if (!strcmp(base, "chage"))    return cmd_chage(argc, argv);

    fprintf(stderr, "usertool: invoke as useradd, usermod, userdel, groupadd, groupmod, groupdel or chage\n");
    return 1;
}
