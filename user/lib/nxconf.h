/* nxconf - the little desktop configuration file.
 *
 * One line per key, plain integers, read at start-up by every desktop
 * component and written by the settings window. No parser library, no
 * dependency on the toolkit that does not exist: just a file.
 */
#pragma once
#include "xlib.h"

#define NXCONF_PATH "/root/.nex/desktop.conf"

struct nxconf {
    int wall;        /* wallpaper preset 0..3 */
    int panelpos;    /* 0 = top, 1 = bottom */
    int panelh;      /* panel height in pixels */
    int fontsize;    /* desktop label size 0 = small, 1 = medium, 2 = large */
};

static int nxconf_atoi(const char *s){
    int v = 0;
    while (*s == ' ') s++;
    while (*s >= '0' && *s <= '9'){ v = v * 10 + (*s - '0'); s++; }
    return v;
}
static int nxconf_clamp(int v, int lo, int hi){
    return v < lo ? lo : v > hi ? hi : v;
}
static void nxconf_defaults(struct nxconf *c){
    c->wall = 0;
    c->panelpos = 1;
    c->panelh = 32;
    c->fontsize = 1;
}
static void nxconf_load(struct nxconf *c){
    nxconf_defaults(c);
    char b[400];
    int fd = open(NXCONF_PATH, O_RDONLY);
    if (fd < 0) return;
    int n = read(fd, b, sizeof b - 1);
    close(fd);
    if (n <= 0) return;
    b[n] = 0;
    char *p = b;
    while (*p){
        char *e = p;
        while (*e && *e != '\n') e++;
        char key[24];
        int k = 0;
        char *q = p;
        while (q < e && *q != '=' && k < 23) key[k++] = *q++;
        key[k] = 0;
        if (q < e && *q == '='){
            int v = nxconf_atoi(q + 1);
            if (!strcmp(key, "wall")) c->wall = v;
            else if (!strcmp(key, "panel")) c->panelpos = v;
            else if (!strcmp(key, "panelh")) c->panelh = v;
            else if (!strcmp(key, "fontsize")) c->fontsize = v;
        }
        p = (*e == '\n') ? e + 1 : e;
    }
    c->wall = nxconf_clamp(c->wall, 0, 3);
    c->panelpos = nxconf_clamp(c->panelpos, 0, 1);
    c->panelh = nxconf_clamp(c->panelh, 26, 48);
    c->fontsize = nxconf_clamp(c->fontsize, 0, 2);
}
static void nxconf_save(const struct nxconf *c){
    char b[160];
    int n = snprintf(b, sizeof b, "wall=%d\npanel=%d\npanelh=%d\nfontsize=%d\n",
                     c->wall, c->panelpos, c->panelh, c->fontsize);
    mkdir("/root/.nex");
    int fd = open(NXCONF_PATH, O_WRONLY | O_CREAT | O_TRUNC);
    if (fd >= 0){ write(fd, b, n); close(fd); }
}
