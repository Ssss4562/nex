/* nxdesk - the Nex desktop.
 *
 * Owns the root window: wallpaper, the folder of desktop files, the
 * rubber-band selection and the desktop menu. Core X primitives only, so
 * nothing here depends on a toolkit or a theme file.
 *
 * Drawing on the root rather than in a full-screen window is deliberate: the
 * window manager keeps its own stacking and a root painter never has to fight
 * it for focus or Z order.
 */
#include "xlib.h"
#include "nxconf.h"

#define PATH_DESK "/root/Desktop"

#define F_TEXT  "-misc-fixed-medium-r-normal--13-120-75-75-c-70-iso8859-1"
#define F_BOLD  "-misc-fixed-bold-r-normal--13-120-75-75-c-70-iso8859-1"

/* desktop labels: white, bold, three sizes */
static const char *F_LABEL[3] = {
    "-misc-fixed-bold-r-normal--13-120-75-75-c-70-iso8859-1",
    "-misc-fixed-bold-r-normal--14-130-75-75-c-70-iso8859-1",
    "-misc-fixed-bold-r-normal--15-140-75-75-c-90-iso8859-1",
};
static const int LABEL_ADV[3] = { 7, 7, 9 };

#define CELL_W 96
#define CELL_H 92
#define GRID_X 26
#define GRID_Y 26
#define MAXI 48

#define MENU_W   236
#define MENU_ITEM 24
#define MENU_SEP  8
#define MENU_HDR  30
#define SUB_W    190

#define ButtonMotionMask (1 << 13)

static uint32_t pm, gc, gcB, gcS, gcBand, gclab;
/* cmp is the live desktop: wallpaper plus icons plus the selection band, and
   it is also the root's background. The server repaints exposed regions from
   it on its own, so a moved window leaves wallpaper behind instead of black,
   and nothing has to be repainted per Expose to keep the icons there. */
static uint32_t cmp;
static int fontsize;
static int panel_h = 32;      /* kept clear of the wallpaper mark */
static uint32_t inwin;              /* input-only window covering the desktop */
static int W, H;

static uint32_t cc_key[160], cc_val[160];
static int cc_n;
static int cl(int v){ return v < 0 ? 0 : v > 255 ? 255 : v; }
static uint32_t col(int r, int g, int b){
    r = cl(r); g = cl(g); b = cl(b);
    uint32_t k = ((uint32_t)r << 16) | ((uint32_t)g << 8) | (uint32_t)b;
    for (int i = 0; i < cc_n; i++) if (cc_key[i] == k) return cc_val[i];
    uint32_t v = xalloc_color(r * 257, g * 257, b * 257);
    if (cc_n < 160){ cc_key[cc_n] = k; cc_val[cc_n] = v; cc_n++; }
    return v;
}

static uint32_t c_selfill, c_seledge,
                c_dim, c_faint, c_accent, c_white, c_page, c_pageedge,
                c_fold, c_rule, c_menubg, c_menuline, c_menuhover;

/* ---- wallpaper ----------------------------------------------------------- */

/* four wallpapers: the same shape, four moods. Top colour, bottom colour,
   and how much of the light pool each channel takes. */
static const int WALL_TOP[4][3] = {
    {22, 27, 34}, {14, 22, 40}, {29, 29, 31}, {18, 30, 26}
};
static const int WALL_BOT[4][3] = {
    {12, 15, 20}, {7, 11, 23}, {15, 15, 17}, {9, 18, 15}
};
static const int WALL_GLOW[4][3] = {
    {1, 1, 2}, {1, 2, 5}, {2, 2, 2}, {1, 3, 2}
};
static int wall_id;

static void base_rgb(int y, int *r, int *g, int *b){
    if (y < 0) y = 0; if (y >= H) y = H - 1;
    int t = y * 256 / (H > 1 ? H - 1 : 1);
    *r = WALL_TOP[wall_id][0] + (WALL_BOT[wall_id][0] - WALL_TOP[wall_id][0]) * t / 256;
    *g = WALL_TOP[wall_id][1] + (WALL_BOT[wall_id][1] - WALL_TOP[wall_id][1]) * t / 256;
    *b = WALL_TOP[wall_id][2] + (WALL_BOT[wall_id][2] - WALL_TOP[wall_id][2]) * t / 256;
}
static void glow_rgb(int rad, int *r, int *g, int *b, int lift){
    *r = *r + lift * WALL_GLOW[wall_id][0];
    *g = *g + lift * WALL_GLOW[wall_id][1] / 2;
    *b = *b + lift * WALL_GLOW[wall_id][2];
}
static int isqrt_i(int v){
    int r = 0;
    while ((r + 1) * (r + 1) <= v) r++;
    return r;
}
/* the wallpaper is a gradient plus one stack of disks; a text cell has to sit
   on exactly the colour underneath it or the label turns into a box */
static void wall_rgb(int x, int y, int *r, int *g, int *b){
    int cx = W * 21 / 20, cy = H * 5 / 4, Rr = H * 23 / 10;
    int dx = x - cx, dy = y - cy;
    int d = isqrt_i(dx * dx + dy * dy);
    base_rgb(y, r, g, b);
    if (d > Rr) return;
    int rad = ((d + 8) / 9) * 9;
    if (rad > Rr) rad = Rr;
    if (rad < 1) rad = 1;
    int t = rad * 256 / Rr;
    int lift = (256 - t) * (256 - t) / 2600;
    if (lift < 1) return;
    base_rgb(cy - rad, r, g, b);
    glow_rgb(rad, r, g, b, lift);
}
static void fillpm(int x, int y, int w, int h, uint32_t c){
    if (w > 0 && h > 0) xfill_color(pm, gc, c, x, y, w, h);
}
static void paint_wallpaper(void){
    for (int y = 0; y < H; y++){
        int r, g, b; base_rgb(y, &r, &g, &b);
        fillpm(0, y, W, 1, col(r, g, b));
    }
    /* one pool of light, its centre off the bottom-right corner, so only a
       soft gradient of it is on screen */
    int cx = W * 21 / 20, cy = H * 5 / 4, R = H * 23 / 10;
    for (int rad = R; rad > 0; rad -= 9){
        int t = rad * 256 / R;
        int lift = (256 - t) * (256 - t) / 2600;
        if (lift < 1) continue;
        int r, g, b; base_rgb(cy - rad, &r, &g, &b);
        glow_rgb(rad, &r, &g, &b, lift);
        uint32_t c = col(r, g, b);
        xset_colors(gc, c, c);
        xarc(pm, gc, cx - rad, cy - rad, rad * 2, rad * 2, 1);
    }
    int by = H - panel_h - 30;
    xset_colors(gc, c_faint, c_faint);
    xfill_rect(pm, gc, 22, by - 12, 26, 1);
    xset_colors(gcB, col(122, 136, 154), col(58, 68, 82));
    xtext(pm, gcB, 22, by + 4, "Nex", 3);
    xset_colors(gcS, col(72, 84, 100), col(40, 48, 60));
    xtext(pm, gcS, 48, by + 3, "0.1", 3);
}

/* ---- desktop items ------------------------------------------------------- */

struct item { char name[56]; int dir; };
static struct item items[MAXI];
static int nitems;
static int selected[MAXI];

/* returns 1 when the directory changed, so a periodic rescan can skip the
   full repaint when nothing moved. Selection is carried across by name: a
   rescan must not drop what the user just picked. */
static int scan_desktop(void){
    char keep[MAXI][56];
    int nkeep = 0, oldn = nitems;
    struct item old[MAXI];
    memcpy(old, items, sizeof old);
    for (int i = 0; i < nitems; i++)
        if (selected[i] && nkeep < MAXI) strcpy(keep[nkeep++], items[i].name);

    nitems = 0;
    int fd = open(PATH_DESK, O_RDONLY);
    if (fd < 0){ mkdir(PATH_DESK); return oldn != 0; }
    static struct nx_dirent de[64];
    int k;
    while ((k = getdents(fd, de, sizeof de)) > 0){
        for (int i = 0; i < k && nitems < MAXI; i++){
            if (!strcmp(de[i].name, ".") || !strcmp(de[i].name, "..")) continue;
            if (de[i].name[0] == '.') continue;
            strncpy(items[nitems].name, de[i].name, 55);
            items[nitems].name[55] = 0;
            items[nitems].dir = (de[i].type == T_DIR);
            selected[nitems] = 0;
            nitems++;
        }
    }
    close(fd);
    for (int i = 1; i < nitems; i++){
        struct item t = items[i];
        int j = i - 1;
        while (j >= 0 && ((items[j].dir < t.dir) ||
                          (items[j].dir == t.dir && strcmp(items[j].name, t.name) > 0))){
            items[j + 1] = items[j]; j--;
        }
        items[j + 1] = t;
    }
    for (int i = 0; i < nitems; i++)
        for (int j = 0; j < nkeep; j++)
            if (!strcmp(keep[j], items[i].name)){ selected[i] = 1; break; }

    if (oldn != nitems) return 1;
    for (int i = 0; i < nitems; i++)
        if (old[i].dir != items[i].dir || strcmp(old[i].name, items[i].name)) return 1;
    return 0;
}
static void item_cell(int i, int *x, int *y){
    *x = GRID_X + (i / 6) * CELL_W;
    *y = GRID_Y + (i % 6) * CELL_H;
}

/* ---- primitives on the root --------------------------------------------- */

static int dragging = -1, rx0, ry0, rx1, ry1;

static void rfill(int x, int y, int w, int h, uint32_t c){
    if (w > 0 && h > 0) xfill_color(cmp, gc, c, x, y, w, h);
}
static void rrect(int x, int y, int w, int h, uint32_t c){
    xset_colors(gc, c, c);
    xdraw_rect(cmp, gc, x, y, w, h);
}
static void rrect_drawable(uint32_t d, int x, int y, int w, int h, uint32_t c){
    xset_colors(gc, c, c);
    xdraw_rect(d, gc, x, y, w, h);
}
static void rtext(uint32_t font, int x, int y, const char *s, int n,
                  uint32_t fg, uint32_t bg){
    xset_colors(font, fg, bg);
    xtext(cmp, font, x, y, s, n);
}

static void icon_folder(int x, int y){
    rfill(x + 1, y + 6, 30, 23, col(60, 134, 190));
    rfill(x + 1, y + 6, 30, 9, col(76, 152, 206));
    rfill(x + 1, y + 6, 30, 1, col(132, 194, 238));
    rfill(x + 1, y + 27, 30, 2, col(40, 96, 142));
    rfill(x + 1, y + 3, 13, 4, col(52, 124, 178));
    rrect(x, y + 2, 32, 28, col(28, 58, 88));
}
static void icon_file(int x, int y){
    rfill(x + 5, y + 2, 22, 28, c_page);
    rfill(x + 20, y + 2, 7, 7, c_fold);
    rrect(x + 4, y + 1, 24, 30, c_pageedge);
    rfill(x + 9, y + 13, 14, 1, c_rule);
    rfill(x + 9, y + 17, 14, 1, c_rule);
    rfill(x + 9, y + 21, 9, 1, c_rule);
}
static void draw_item(int i, int sel){
    int x, y;
    item_cell(i, &x, &y);
    /* the cell is reset to the wallpaper first: a renamed entry is shorter or
       longer than the old one and anything left over shows as stray glyphs */
    xcopy_area(cmp, gc, pm, x, y, CELL_W, CELL_H, x, y);
    int ix = x + (CELL_W - 32) / 2, iy = y + 8;
    if (sel){
        rfill(ix - 8, iy - 5, 48, 42, c_selfill);
        rrect(ix - 8, iy - 5, 48, 42, c_seledge);
    }
    if (items[i].dir) icon_folder(ix, iy); else icon_file(ix, iy);

    int adv = LABEL_ADV[fontsize];
    int maxc = (CELL_W - 8) / adv;
    char lab[32];
    int n = strlen(items[i].name);
    if (n > maxc) n = maxc;
    memcpy(lab, items[i].name, n); lab[n] = 0;
    int tw = n * adv;
    int lx = x + (CELL_W - tw) / 2, ly = y + 62;
    if (sel){
        rfill(lx - 5, ly - 3, tw + 10, 20, c_selfill);
        rtext(gclab, lx, ly + 12, lab, n, c_white, c_selfill);
    } else {
        /* white bold on the wallpaper: the cell background has to be the
           exact colour underneath or the label shows up as a box */
        int r, g, b; wall_rgb(lx + (tw >> 1), ly + 6, &r, &g, &b);
        rtext(gclab, lx, ly + 12, lab, n, col(255, 255, 255), col(r, g, b));
    }
}
static void draw_items(int x0, int y0, int x1, int y1){
    for (int i = 0; i < nitems; i++){
        int x, y; item_cell(i, &x, &y);
        if (x > x1 || x + CELL_W < x0 || y > y1 || y + CELL_H < y0) continue;
        draw_item(i, selected[i]);
    }
}
static void draw_band(int x, int y, int w, int h){
    if (w <= 0 || h <= 0) return;
    /* the band is a dashed frame, not a slab: a filled marquee over the icons
       is what made the old selection glare */
    uint32_t dash = col(96, 128, 164);
    xset_colors(gcBand, dash, dash);
    for (int i = 0; i < w; i += 10){
        int seg = w - i < 6 ? w - i : 6;
        xfill_rect(cmp, gcBand, x + i, y, seg, 1);
        xfill_rect(cmp, gcBand, x + i, y + h - 1, seg, 1);
    }
    for (int i = 0; i < h; i += 10){
        int seg = h - i < 6 ? h - i : 6;
        xfill_rect(cmp, gcBand, x, y + i, 1, seg);
        xfill_rect(cmp, gcBand, x + w - 1, y + i, 1, seg);
    }
}

static void repaint(int x, int y, int w, int h){
    if (x < 0){ w += x; x = 0; } if (y < 0){ h += y; y = 0; }
    if (x + w > W) w = W - x; if (y + h > H) h = H - y;
    if (w <= 0 || h <= 0) return;
    /* compose on the offscreen surface, then show it in one copy: the screen
       never sees a half-drawn frame */
    xcopy_area(cmp, gc, pm, x, y, w, h, x, y);
    draw_items(x - CELL_W, y - CELL_H, x + w, y + h);
    if (dragging >= 0){
        int bx = rx0 < rx1 ? rx0 : rx1, by = ry0 < ry1 ? ry0 : ry1;
        int bw = (rx0 < rx1 ? rx1 - rx0 : rx0 - rx1);
        int bh = (ry0 < ry1 ? ry1 - ry0 : ry0 - ry1);
        draw_band(bx, by, bw, bh);
    }
    xcopy_area(X.root, gc, cmp, x, y, w, h, x, y);
}
static void repaint_all(void){ repaint(0, 0, W, H); }

/* ---- menu ---------------------------------------------------------------- */

enum { MI_CMD, MI_SEP, MI_SUB };
enum { SM_FILES, SM_TOOLS };
enum { A_NONE, A_SPAWN, A_CREATE_DIR, A_RESTART_WM, A_EXIT,
       A_OPEN, A_RENAME, A_DELETE, A_PROPS, A_TERM_HERE };
struct ment { const char *label, *cmd; int kind, act; };
#define TERM(t) "/bin/xterm -e /bin/sh -c " t

/* the bare desktop gets the short list: launch, make, tools, session */
static const struct ment TOP[] = {
    {"Terminal",                "/bin/xterm",              MI_CMD, A_SPAWN},
    {"Text editor",             "/bin/xedit",              MI_CMD, A_SPAWN},
    {0, 0, MI_SEP, 0},
    {"Create file",             0,                         MI_SUB, SM_FILES},
    {"Create folder",           0,                         MI_CMD, A_CREATE_DIR},
    {0, 0, MI_SEP, 0},
    {"Tools",                   0,                         MI_SUB, SM_TOOLS},
    {"Settings",                "/bin/nxsettings",         MI_CMD, A_SPAWN},
    {0, 0, MI_SEP, 0},
    {"Restart window manager",  0,                         MI_CMD, A_RESTART_WM},
    {"Exit desktop",            0,                         MI_CMD, A_EXIT},
};
#define NTOP ((int)(sizeof TOP / sizeof TOP[0]))

/* right click that lands on an icon: what can be done to that one entry */
static const struct ment ITEMFILE[] = {
    {"Open",               0, MI_CMD, A_OPEN},
    {"Rename",             0, MI_CMD, A_RENAME},
    {"Delete",             0, MI_CMD, A_DELETE},
    {0, 0, MI_SEP, 0},
    {"Properties",         0, MI_CMD, A_PROPS},
};
#define NITEMFILE ((int)(sizeof ITEMFILE / sizeof ITEMFILE[0]))
static const struct ment ITEMDIR[] = {
    {"Open",               0, MI_CMD, A_OPEN},
    {"Open in terminal",   0, MI_CMD, A_TERM_HERE},
    {"Rename",             0, MI_CMD, A_RENAME},
    {"Delete",             0, MI_CMD, A_DELETE},
    {0, 0, MI_SEP, 0},
    {"Properties",         0, MI_CMD, A_PROPS},
};
#define NITEMDIR ((int)(sizeof ITEMDIR / sizeof ITEMDIR[0]))

static const struct ment FILES[] = {
    {"Empty text file", "txt"},
    {"Python script",   "py"},
    {"Shell script",    "sh"},
    {"C source",        "c"},
    {"Markdown",        "md"},
    {"JSON file",       "json"},
};
#define NFILES ((int)(sizeof FILES / sizeof FILES[0]))

static const struct ment TOOLS[] = {
    {"System information", TERM("fastfetch")},
    {"Processes",          TERM("top")},
    {"Memory usage",       TERM("free")},
    {"Python 3",           TERM("python3")},
    {"Services",           TERM("rc-status")},
    {"Network",            TERM("ifconfig")},
    {"Calculator",         "/usr/bin/xcalc"},
    {"Clock",              "/usr/bin/xclock -update 1"},
};
#define NTOOLS ((int)(sizeof TOOLS / sizeof TOOLS[0]))

/* whichever list is currently on screen */
static const struct ment *M = TOP;
static int MN = NTOP;
static int m_item = -1;          /* icon this menu belongs to, -1 for desktop */

static uint32_t mwin, swin;
static int mopen, sopen, mhov = -1, shov = -1;
static int m_x, m_y, m_w, m_h;
static int s_x, s_y, s_w, s_h;
static int sub_id = -1;

static const struct ment *SUB;   /* list the submenu is showing */
static int NSUB;

/* everything is launched through /bin/sh: menu lines are shell words, so
   PATH, -e and & work exactly the way they would in a terminal */
static void spawn(const char *cmd){
    static char *env[] = {
        "DISPLAY=:0", "HOME=/root", "USER=root", "SHELL=/bin/sh", "TERM=xterm",
        "PATH=/usr/local/bin:/usr/bin:/bin:/usr/sbin:/sbin",
        "XDG_RUNTIME_DIR=/tmp", "XLOCALEDIR=/usr/share/X11/locale",
        "XFILESEARCHPATH=/usr/share/X11/app-defaults/%N%C:/usr/share/X11/app-defaults/%N",
        0
    };
    char *av[] = { "/bin/sh", "-c", (char *)cmd, 0 };
    if (fork() == 0){ execve_env(av[0], av, env); exit(1); }
}
static void create_entry(const char *ext, int dir);
static void menu_action(int i);
static void sub_action(int i);

static int top_h(void){
    int h = MENU_HDR + 4;
    for (int i = 0; i < MN; i++) h += M[i].kind == MI_SEP ? MENU_SEP : MENU_ITEM;
    return h + 4;
}

static void paint_menu(void){
    xset_colors(gc, c_menubg, c_menubg);
    xfill_color(mwin, gc, c_menubg, 0, 0, m_w, m_h);
    rrect_drawable(mwin, 0, 0, m_w - 1, m_h - 1, c_menuline);
    xset_colors(gc, c_accent, c_accent);
    xfill_rect(mwin, gc, 0, 0, 3, m_h);
    xset_colors(gcB, c_white, c_menubg);
    xtext(mwin, gcB, 16, 20, "Nex", 3);
    xset_colors(gcS, c_faint, c_menubg);
    if (m_item >= 0){
        char lab[34];
        int n = strlen(items[m_item].name);
        if (n > 31) n = 31;
        memcpy(lab, items[m_item].name, n); lab[n] = 0;
        xtext(mwin, gcS, 40, 20, lab, n);
    } else {
        xtext(mwin, gcS, 40, 20, "desktop", 7);
    }

    int yy = MENU_HDR;
    for (int i = 0; i < MN; i++){
        if (M[i].kind == MI_SEP){
            xset_colors(gc, c_menuline, c_menuline);
            xfill_rect(mwin, gc, 10, yy + MENU_SEP / 2, m_w - 22, 1);
            yy += MENU_SEP;
            continue;
        }
        int on = (mhov == i);
        if (on){
            xset_colors(gc, c_menuhover, c_menuhover);
            xfill_rect(mwin, gc, 3, yy, m_w - 6, MENU_ITEM);
            xset_colors(gc, c_accent, c_accent);
            xfill_rect(mwin, gc, 3, yy, 2, MENU_ITEM);
        }
        xset_colors(gcS, on ? c_white : c_dim, on ? c_menuhover : c_menubg);
        xtext(mwin, gcS, 16, yy + 16, M[i].label, strlen(M[i].label));
        if (M[i].kind == MI_SUB){
            xset_colors(gcS, on ? c_white : c_faint, on ? c_menuhover : c_menubg);
            xtext(mwin, gcS, m_w - 22, yy + 16, ">", 1);
        }
        yy += MENU_ITEM;
    }
}

static void paint_sub(void){
    xset_colors(gc, c_menubg, c_menubg);
    xfill_color(swin, gc, c_menubg, 0, 0, s_w, s_h);
    rrect_drawable(swin, 0, 0, s_w - 1, s_h - 1, c_menuline);
    for (int i = 0; i < NSUB; i++){
        int yy = 6 + i * MENU_ITEM;
        int on = (shov == i);
        if (on){
            xset_colors(gc, c_menuhover, c_menuhover);
            xfill_rect(swin, gc, 1, yy, s_w - 2, MENU_ITEM);
            xset_colors(gc, c_accent, c_accent);
            xfill_rect(swin, gc, 1, yy, 2, MENU_ITEM);
        }
        xset_colors(gcS, on ? c_white : c_dim, on ? c_menuhover : c_menubg);
        xtext(swin, gcS, 14, yy + 16, SUB[i].label, strlen(SUB[i].label));
    }
}

static void close_sub(void){
    if (!sopen) return;
    sopen = 0; shov = -1;
    xunmap(swin);
    xflush();
}
static void close_menu(void){
    if (!mopen) return;
    close_sub();
    mopen = 0; mhov = -1;
    xunmap(mwin);
    /* give the pointer back before anything else can own it */
    xungrab_pointer();
    xflush();
}
static void open_sub(int parent){
    if (parent < 0 || parent >= MN) return;
    sub_id = M[parent].act;
    if (sub_id == SM_FILES){ SUB = FILES; NSUB = NFILES; }
    else { SUB = TOOLS; NSUB = NTOOLS; }
    s_w = SUB_W;
    s_h = 6 + NSUB * MENU_ITEM + 4;
    s_x = m_x + m_w - 4;
    if (s_x + s_w > W - 4) s_x = m_x - s_w + 4;   /* flip to the other side */
    if (s_x < 4) s_x = 4;
    int rowy = MENU_HDR;
    for (int i = 0; i < parent; i++) rowy += M[i].kind == MI_SEP ? MENU_SEP : MENU_ITEM;
    s_y = m_y + rowy;
    if (s_y + s_h > H - 4) s_y = H - 4 - s_h;
    if (s_y < 4) s_y = 4;
    if (!swin)
        swin = xcreate_popup(X.root, s_x, s_y, s_w, s_h, c_menubg,
                             ExposureMask | ButtonPressMask | PointerMotionMask);
    xmove_resize(swin, s_x, s_y, s_w, s_h);
    xmap(swin);
    xraise_window(swin);          /* popups are unmanaged: keep them on top */
    sopen = 1;
    shov = -1;
    xflush();
    paint_sub();
    xflush();
}
static void open_menu(int x, int y){
    m_w = MENU_W; m_h = top_h();
    m_x = x; m_y = y;
    if (m_x + m_w > W - 4) m_x = W - 4 - m_w;
    if (m_y + m_h > H - 4) m_y = H - 4 - m_h;
    if (m_x < 4) m_x = 4;
    if (m_y < 4) m_y = 4;
    if (!mwin)
        mwin = xcreate_popup(X.root, m_x, m_y, m_w, m_h, c_menubg,
                             ExposureMask | ButtonPressMask | PointerMotionMask);
    xmove_resize(mwin, m_x, m_y, m_w, m_h);
    xmap(mwin);
    xraise_window(mwin);
    paint_menu();
    xflush();
    /* every click and every motion while the menu is up arrives here, which
       is what makes an outside click close it instead of landing on whatever
       happens to sit underneath */
    xgrab_pointer(mwin, ButtonPressMask | ButtonReleaseMask | PointerMotionMask);
    mopen = 1;
    mhov = -1;
}

static int in_box(int x, int y, int bx, int by, int bw, int bh){
    return x >= bx && x < bx + bw && y >= by && y < by + bh;
}
static int top_hit(int x, int y){
    if (x < 0 || x >= m_w || y < 0 || y >= m_h) return -2;
    int yy = MENU_HDR;
    for (int i = 0; i < MN; i++){
        int h = M[i].kind == MI_SEP ? MENU_SEP : MENU_ITEM;
        if (y >= yy && y < yy + h) return M[i].kind == MI_SEP ? -1 : i;
        yy += h;
    }
    return -1;
}
static int sub_hit(int x, int y){
    if (x < 0 || x >= s_w || y < 0 || y >= s_h) return -2;
    int i = (y - 6) / MENU_ITEM;
    if (y < 6 || i < 0 || i >= NSUB) return -1;
    return i;
}

/* ---- creating entries ---------------------------------------------------- */

static void create_entry(const char *ext, int dir){
    char name[64], path[160];
    for (int n = 1; n < 100; n++){
        if (n == 1) snprintf(name, sizeof name, "untitled%s%s", dir ? "" : ".",
                             dir ? "" : ext);
        else snprintf(name, sizeof name, "untitled-%d%s%s", n, dir ? "" : ".",
                      dir ? "" : ext);
        snprintf(path, sizeof path, "%s/%s", PATH_DESK, name);
        int fd = open(path, O_RDONLY);
        if (fd >= 0){ close(fd); continue; }
        if (dir) mkdir(path);
        else {
            int w = open(path, O_WRONLY | O_CREAT | O_TRUNC);
            if (w >= 0) close(w);
        }
        break;
    }
    scan_desktop();
    repaint_all();
    xflush();
}

static void dlg_open_rename(int i);
static void dlg_open_props(int i);
static void delete_item(int i);
static void term_here(int i);
static void open_item(int i);

static void menu_action(int i){
    const struct ment *m = &M[i];
    switch (m->act){
    case A_SPAWN:       spawn(m->cmd); break;
    case A_CREATE_DIR:  create_entry("", 1); break;
    case A_RESTART_WM: {
        uint32_t d[5] = {0, 0, 0, 0, 0};
        uint32_t a = xintern("_JWM_RESTART");
        xsend_msg(X.root, X.root, a, 0x180000, d);
        xflush();
        break;
    }
    case A_EXIT:        spawn("killall Xfbdev"); break;
    case A_OPEN:        if (m_item >= 0) open_item(m_item); break;
    case A_TERM_HERE:   if (m_item >= 0) term_here(m_item); break;
    case A_RENAME:      if (m_item >= 0) dlg_open_rename(m_item); break;
    case A_DELETE:      if (m_item >= 0) delete_item(m_item); break;
    case A_PROPS:       if (m_item >= 0) dlg_open_props(m_item); break;
    }
}
static void sub_action(int i){
    if (i < 0 || i >= NSUB) return;
    if (sub_id == SM_FILES) create_entry(SUB[i].cmd, 0);
    else if (SUB[i].cmd) spawn(SUB[i].cmd);
}

/* ---- selection ----------------------------------------------------------- */

static void select_in_band(void){
    int x0 = rx0 < rx1 ? rx0 : rx1, x1 = rx0 < rx1 ? rx1 : rx0;
    int y0 = ry0 < ry1 ? ry0 : ry1, y1 = ry0 < ry1 ? ry1 : ry0;
    for (int i = 0; i < nitems; i++){
        int x, y; item_cell(i, &x, &y);
        int hit = !(x + CELL_W < x0 || x > x1 || y + CELL_H < y0 || y > y1);
        selected[i] = hit;
    }
}
static void clear_selection(void){
    for (int i = 0; i < nitems; i++) selected[i] = 0;
}

/* ---- open on double click ------------------------------------------------ */

static int last_click_i = -1, last_click_t;
static void open_item(int i){
    char path[160];
    snprintf(path, sizeof path, "%s/%s", PATH_DESK, items[i].name);
    if (items[i].dir) return;                 /* no file manager to open it with */
    int n = strlen(items[i].name);
    const char *ext = n > 3 ? items[i].name + n - 3 : "";
    char cmd[220];
    if (!strcmp(ext, ".sh") || !strcmp(ext, ".py"))
        snprintf(cmd, sizeof cmd, "/bin/xterm -e %s", path);
    else
        snprintf(cmd, sizeof cmd, "/bin/xedit %s", path);
    spawn(cmd);
}
static int item_at(int x, int y){
    for (int i = 0; i < nitems; i++){
        int cx, cy; item_cell(i, &cx, &cy);
        if (x >= cx && x < cx + CELL_W && y >= cy && y < cy + CELL_H) return i;
    }
    return -1;
}

/* ---- dialogs: rename and properties -------------------------------------- */

/* JWM is a click-to-focus window manager, so the dialog takes keyboard focus
   for itself while it is up and hands it back the moment it closes */
static uint32_t dwin, dgc, dgcB, dgcS;
static int dopen, dmode, ditem, dcur, dlen, dsel;
static char dtext[64], dtitle[40], derr[48];
static char dbody[5][96];
static int dnbody;
static int fx0, fy0, fx1 = -1, fy1 = -1;   /* desktop damage, coalesced */

#define DLG_W 440
#define DLG_H 172
#define ID_OK 1
#define R_OK   150
#define R_CANCEL 158

static void civil(int t, int *Y, int *M_, int *D, int *h, int *mi){
    int days = t / 86400, rem = t % 86400;
    *h = rem / 3600; *mi = (rem / 60) % 60;
    int z = days + 719468;
    int era = (z >= 0 ? z : z - 146096) / 146097;
    int doe = z - era * 146097;
    int yoe = (doe - doe / 1460 + doe / 36524 - doe / 146096) / 365;
    int y = yoe + era * 400;
    int doy = doe - (365 * yoe + yoe / 4 - yoe / 100);
    int mp = (5 * doy + 2) / 153;
    int d = doy - (153 * mp + 2) / 5 + 1;
    int m = mp + (mp < 10 ? 3 : -9);
    *Y = y + (m <= 2); *M_ = m; *D = d;
}

static void dfill(int x, int y, int w, int h, uint32_t c){
    if (w > 0 && h > 0) xfill_color(dwin, dgc, c, x, y, w, h);
}
static void dtext_(uint32_t g, int x, int y, const char *s, uint32_t fg, uint32_t bg){
    xset_colors(g, fg, bg);
    xtext(dwin, g, x, y, s, strlen(s));
}

static void dlg_paint(void){
    dfill(0, 0, DLG_W, DLG_H, c_menubg);
    dfill(0, 0, DLG_W, 3, c_accent);
    dtext_(dgcB, 22, 30, dtitle, c_white, c_menubg);
    dtext_(dgcS, 22, 48, dmode == ID_OK ? "type a new name, enter to keep" :
                                       "enter or esc to close", c_faint, c_menubg);
    for (int i = 0; i < dnbody; i++)
        dtext_(dgcS, 22, 78 + i * 18, dbody[i], c_dim, c_menubg);

    if (dmode == ID_OK){
        int by = 92, bx = 20, bw = DLG_W - 40;
        dfill(bx, by, bw, 30, col(18, 21, 26));
        xset_colors(dgc, c_accent, c_accent);
        xdraw_rect(dwin, dgc, bx, by, bw, 30);
        /* the whole name starts selected, like every other rename box: the
           first keystroke replaces it instead of appending */
        char left[64], right[64];
        int l = dcur > 63 ? 63 : dcur;
        memcpy(left, dtext, l); left[l] = 0;
        int r = dlen - dcur; if (r < 0) r = 0;
        memcpy(right, dtext + dcur, r); right[r] = 0;
        int adv = 7;
        int tx = bx + 9, ty = by + 21;
        if (dsel){
            int tw = dlen * adv;
            xfill_color(dwin, dgc, c_selfill, tx - 3, by + 6, tw + 6, 18);
            xset_colors(dgc, c_white, c_selfill);
            xtext(dwin, dgc, tx, ty, dtext, dlen);
        } else {
            xset_colors(dgc, c_white, col(18, 21, 26));
            xtext(dwin, dgc, tx, ty, left, strlen(left));
            int cx = tx + l * adv;
            xfill_color(dwin, dgc, c_seledge, cx, by + 7, 1, 16);
            xtext(dwin, dgc, cx + 1, ty, right, strlen(right));
        }
        if (derr[0]) dtext_(dgcS, 22, DLG_H - 26, derr, col(214, 94, 100), c_menubg);
        else dtext_(dgcS, 22, DLG_H - 26, "esc to cancel", c_faint, c_menubg);
    }
    xflush();
}

static void dlg_close(void){
    if (!dopen) return;
    dopen = 0;
    xunmap(dwin);
    xflush();
}
static void dlg_open(int mode, const char *title){
    if (!dwin){
        dwin = xcreate_window(X.root, (W - DLG_W) / 2, (H - DLG_H) / 3,
                              DLG_W, DLG_H, c_menubg,
                              KeyPressMask | ExposureMask);
        xset_delete_protocol(dwin);
        dgc  = xcreate_gc(dwin, c_dim, c_menubg);  xset_font(dgc, F_TEXT);
        dgcB = xcreate_gc(dwin, c_white, c_menubg); xset_font(dgcB, F_BOLD);
        dgcS = xcreate_gc(dwin, c_faint, c_menubg); xset_font(dgcS, F_TEXT);
    }
    dmode = mode;
    snprintf(dtitle, sizeof dtitle, "%s", title);
    derr[0] = 0;
    dopen = 1;
    xset_title(dwin, title);
    xmap(dwin);
    xraise_window(dwin);
    xset_input_focus(dwin);
    dlg_paint();
}

static void dlg_open_rename(int i){
    ditem = i;
    snprintf(dtext, sizeof dtext, "%s", items[i].name);
    dlen = strlen(dtext);
    dcur = dlen;
    dsel = 1;
    dnbody = 0;
    dlg_open(ID_OK, "Rename");
}
static void dlg_open_props(int i){
    char path[160];
    snprintf(path, sizeof path, "%s/%s", PATH_DESK, items[i].name);
    struct nx_stat st;
    dnbody = 0;
    snprintf(dbody[dnbody++], sizeof dbody[0], "Name   %s", items[i].name);
    snprintf(dbody[dnbody++], sizeof dbody[0], "Type   %s",
             items[i].dir ? "Folder" : "File");
    if (stat(path, &st) == 0){
        char sz[32];
        if (st.size >= 1024 * 1024)
            snprintf(sz, sizeof sz, "%u.%u MB", st.size / (1024 * 1024),
                     (st.size % (1024 * 1024)) * 10 / (1024 * 1024));
        else if (st.size >= 1024)
            snprintf(sz, sizeof sz, "%u.%u KB", st.size / 1024,
                     (st.size % 1024) * 10 / 1024);
        else
            snprintf(sz, sizeof sz, "%u bytes", st.size);
        snprintf(dbody[dnbody++], sizeof dbody[0], "Size   %s", sz);
        int Y, Mo, D, hh, mi;
        civil((int)st.mtime, &Y, &Mo, &D, &hh, &mi);
        snprintf(dbody[dnbody++], sizeof dbody[0], "Modified   %04d-%02d-%02d %02d:%02d",
                 Y, Mo, D, hh, mi);
    }
    snprintf(dbody[dnbody++], sizeof dbody[0], "Path   %s", path);
    dlg_open(0, "Properties");
}

static int dlg_path(char *out, int n, const char *name){
    return snprintf(out, n, "%s/%s", PATH_DESK, name);
}
static int exists(const char *p){
    int fd = open(p, O_RDONLY);
    if (fd >= 0){ close(fd); return 1; }
    return 0;
}
static void dlg_commit_rename(void){
    if (ditem < 0 || ditem >= nitems) return;
    dtext[dlen] = 0;
    if (!dlen){ snprintf(derr, sizeof derr, "a name is required"); dlg_paint(); return; }
    if (dtext[0] == '.' || strchr(dtext, '/')){
        snprintf(derr, sizeof derr, "no leading dot, no slashes");
        dlg_paint(); return;
    }
    if (!strcmp(dtext, items[ditem].name)){ dlg_close(); return; }
    char a[160], b[160];
    dlg_path(a, sizeof a, items[ditem].name);
    dlg_path(b, sizeof b, dtext);
    if (exists(b)){
        snprintf(derr, sizeof derr, "that name is already taken");
        dlg_paint(); return;
    }
    if (rename(a, b) != 0){
        snprintf(derr, sizeof derr, "rename failed");
        dlg_paint(); return;
    }
    dlg_close();
    scan_desktop();
    repaint_all();
    xflush();
}
static void dlg_key(uint8_t *ev){
    int state = ev[28] | (ev[29] << 8);
    uint32_t ks = xkeysym(ev[1], state);
    if (ks == 0xFF1B){ dlg_close(); return; }
    if (dmode != ID_OK){ if (ks == 0xFF0D) dlg_close(); return; }
    if (ks == 0xFF0D){ dlg_commit_rename(); return; }
    if (ks == 0xFF08){
        if (dsel){ dlen = dcur = 0; dtext[0] = 0; dsel = 0; derr[0] = 0; dlg_paint(); return; }
        if (dcur > 0){
            memmove(dtext + dcur - 1, dtext + dcur, dlen - dcur + 1);
            dcur--; dlen--; derr[0] = 0; dlg_paint();
        }
        return;
    }
    if (ks == 0xFFFF){                       /* Delete */
        if (dsel){ dlen = dcur = 0; dtext[0] = 0; dsel = 0; derr[0] = 0; dlg_paint(); return; }
        if (dcur < dlen){
            memmove(dtext + dcur, dtext + dcur + 1, dlen - dcur);
            dlen--; derr[0] = 0; dlg_paint();
        }
        return;
    }
    if (ks == 0xFF51){ dsel = 0; if (dcur > 0){ dcur--; } dlg_paint(); return; }
    if (ks == 0xFF53){ dsel = 0; if (dcur < dlen){ dcur++; } dlg_paint(); return; }
    if (ks == 0xFF50){ dsel = 0; dcur = 0; dlg_paint(); return; }
    if (ks == 0xFF57){ dsel = 0; dcur = dlen; dlg_paint(); return; }
    if (ks >= 32 && ks < 127 && dlen < 63){
        if (dsel){ dlen = dcur = 0; dtext[0] = 0; dsel = 0; }
        memmove(dtext + dcur + 1, dtext + dcur, dlen - dcur + 1);
        dtext[dcur] = (char)ks;
        dcur++; dlen++; derr[0] = 0; dlg_paint();
    }
}

/* ---- destructive / exploratory actions ----------------------------------- */

static void run(char *const av[]){
    static char *env[] = {
        "DISPLAY=:0", "HOME=/root", "USER=root", "SHELL=/bin/sh", "TERM=xterm",
        "PATH=/usr/local/bin:/usr/bin:/bin:/usr/sbin:/sbin", 0
    };
    if (fork() == 0){ execve_env(av[0], av, env); exit(1); }
}
static void delete_item(int i){
    char path[160];
    dlg_path(path, sizeof path, items[i].name);
    if (items[i].dir){
        /* rmdir refuses a folder with anything in it, and the desktop has no
           confirm dialog, so the recursive case runs through rm */
        if (rmdir(path) != 0){
            char *av[] = { "/bin/rm", "-rf", "--", path, 0 };
            run(av);
        }
    } else {
        unlink(path);
    }
    scan_desktop();
    repaint_all();
    xflush();
}
static void term_here(int i){
    /* The file name must never reach a shell as text: it goes in as a separate argument ($1) of a fixed script. */
    static char full[200];
    snprintf(full, sizeof full, "%s/%s", PATH_DESK, items[i].name);
    char *av[] = { "/bin/xterm", "-e", "/bin/sh", "-c", "cd -- \"$1\" 2>/dev/null; exec /bin/sh", "sh", full, 0 };
    run(av);
}


/* ---- events -------------------------------------------------------------- */
static void on_button(int gx, int gy, int button){
    if (mopen){
        int lx = gx - m_x, ly = gy - m_y;
        if (sopen && in_box(gx, gy, s_x, s_y, s_w, s_h)){
            int it = sub_hit(gx - s_x, gy - s_y);
            if (it >= 0){ close_menu(); sub_action(it); }
            return;
        }
        if (in_box(gx, gy, m_x, m_y, m_w, m_h)){
            int it = top_hit(lx, ly);
            if (it >= 0){
                if (M[it].kind == MI_SUB){
                    /* pressing the submenu row keeps it open and lets the
                       pointer walk into it */
                    if (!sopen) open_sub(it);
                } else { close_menu(); menu_action(it); xflush(); }
            } else if (it == -1 && ly >= MENU_HDR) close_sub();
            else if (ly < MENU_HDR) close_menu();
            return;
        }
        close_menu();
        return;
    }

    if (button == 3){
        /* a right click that lands on an icon edits that icon, anything else
           gets the short desktop list */
        int i = item_at(gx, gy);
        if (i >= 0){
            if (!selected[i]){
                clear_selection();
                selected[i] = 1;
                repaint_all();
            }
            m_item = i;
            M = items[i].dir ? ITEMDIR : ITEMFILE;
            MN = items[i].dir ? NITEMDIR : NITEMFILE;
        } else {
            m_item = -1;
            M = TOP;
            MN = NTOP;
        }
        open_menu(gx, gy);
        return;
    }
    if (button != 1) return;

    int i = item_at(gx, gy);
    int t = time();
    if (i >= 0){
        if (i == last_click_i && t - last_click_t < 2){
            open_item(i); last_click_i = -1;
        } else {
            clear_selection(); selected[i] = 1;
            last_click_i = i; last_click_t = t;
            repaint_all(); xflush();
        }
        return;
    }
    last_click_i = -1;
    clear_selection();
    dragging = 0;
    rx0 = rx1 = gx; ry0 = ry1 = gy;
    repaint_all(); xflush();
}

static void on_release(int gx, int gy){
    (void)gx; (void)gy;
    if (dragging < 0) return;
    dragging = -1;
    select_in_band();
    repaint_all();
    xflush();
}

static void on_motion(int gx, int gy){
    if (mopen){
        if (sopen && in_box(gx, gy, s_x, s_y, s_w, s_h)){
            int it = sub_hit(gx - s_x, gy - s_y);
            if (it != shov){ shov = it; paint_sub(); xflush(); }
            return;
        }
        if (in_box(gx, gy, m_x, m_y, m_w, m_h)){
            int it = top_hit(gx - m_x, gy - m_y);
            if (it >= 0 && M[it].kind == MI_SUB){
                if (!sopen || it != mhov) open_sub(it);
            } else if (sopen) close_sub();
            if (it != mhov){ mhov = it; paint_menu(); xflush(); }
            return;
        }
        /* off the menu and off the submenu: the submenu goes, the menu waits */
        if (sopen){
            close_sub();
            mhov = -1;
            paint_menu();
            xflush();
        }
        return;
    }
    if (dragging < 0) return;

    int ox0 = rx0 < rx1 ? rx0 : rx1, oy0 = ry0 < ry1 ? ry0 : ry1;
    int ow = (rx0 < rx1 ? rx1 - rx0 : rx0 - rx1) + 1;
    int oh = (ry0 < ry1 ? ry1 - ry0 : ry0 - ry1) + 1;
    rx1 = gx; ry1 = gy;
    int nw = (rx0 < rx1 ? rx1 - rx0 : rx0 - rx1) + 1;
    int nh = (ry0 < ry1 ? ry1 - ry0 : ry0 - ry1) + 1;
    int nx = rx0 < rx1 ? rx0 : rx1, ny = ry0 < ry1 ? ry0 : ry1;
    int ux = ox0 < nx ? ox0 : nx, uy = oy0 < ny ? oy0 : ny;
    int uw = (ox0 + ow > nx + nw ? ox0 + ow : nx + nw) - ux;
    int uh = (oy0 + oh > ny + nh ? oy0 + oh : ny + nh) - uy;
    repaint(ux - 2, uy - 2, uw + 4, uh + 4);
    xflush();
}

int main(int argc, char **argv){
    (void)argc; (void)argv;
    if (xopen() < 0){ fprintf(2, "nxdesk: cannot connect to X server\n"); return 1; }
    W = X.w ? X.w : 1024;
    H = X.h ? X.h : 768;

    c_dim     = col(146, 158, 174);
    c_faint   = col(104, 116, 132);
    c_accent  = col(74, 158, 216);
    /* selection has to read against a blue folder icon, so it is a deeper
       slate blue than the accent and carries its own bright edge */
    c_selfill = col(46, 64, 86);
    c_seledge = col(104, 138, 172);
    c_white   = col(238, 243, 249);
    c_page    = col(214, 222, 232);
    c_pageedge= col(150, 162, 176);
    c_fold    = col(168, 180, 194);
    c_rule    = col(120, 132, 148);
    c_menubg  = col(27, 31, 37);
    c_menuline= col(52, 59, 69);
    c_menuhover = col(41, 48, 58);

    pm = xcreate_pixmap(X.root, W, H, X.depth ? X.depth : 24);
    cmp = xcreate_pixmap(X.root, W, H, X.depth ? X.depth : 24);
    gc = xcreate_gc(pm, 0, 0);
    gcB = xcreate_gc(pm, 0, 0); xset_font(gcB, F_BOLD);
    gcS = xcreate_gc(pm, 0, 0); xset_font(gcS, F_TEXT);
    gcBand = xcreate_gc(X.root, 0, 0);

    struct nxconf cfg;
    nxconf_load(&cfg);
    wall_id = cfg.wall;
    fontsize = cfg.fontsize;
    panel_h = cfg.panelh;
    gclab = xcreate_gc(pm, 0, 0);
    xset_font(gclab, F_LABEL[fontsize]);

    /* the window manager already owns the root's button events, so the
       desktop listens through an input-only child that sits below every
       real window: clicks that reach the bare desktop arrive here, clicks
       on a window never do */
    inwin = xcreate_input(X.root, 0, 0, W, H,
                          ButtonPressMask | ButtonReleaseMask |
                          ButtonMotionMask | PointerMotionMask);

    paint_wallpaper();
    /* the composite goes in as the root background: the server then restores
       whatever a window uncovers straight from the composed desktop, icons
       included, so dragging never leaves a black trail and never needs a
       client repaint to cover one */
    xset_bg_pixmap(X.root, cmp);
    xclear(X.root);
    mkdir(PATH_DESK);

    /* started before the window manager, this window is already at the
       bottom of the stack; the lower is belt and braces */
    xmap(inwin);
    xlower_window(inwin);
    xselect_input(X.root, ExposureMask | SubstructureNotifyMask);
    scan_desktop();
    repaint_all();
    xflush();

    int settle = 3, tick = 0;
    for (;;){
        uint8_t ev[32];
        int pending = fx0 <= fx1 && fy0 <= fy1;
        int r = xnext_event(ev, pending ? 40 : 400);
        if (r < 0) break;
        if (r == 0){
            /* root damage is collected and applied once, on an idle tick:
               repainting per Expose is what makes icons and labels strobe
               while a window is dragged across the desktop */
            if (pending){
                int x0 = fx0 < 0 ? 0 : fx0, y0 = fy0 < 0 ? 0 : fy0;
                int x1 = fx1 > W ? W : fx1, y1 = fy1 > H ? H : fy1;
                fx0 = fy0 = 0; fx1 = fy1 = -1;
                if (x1 > x0 && y1 > y0) repaint(x0, y0, x1 - x0, y1 - y0);
                xflush();
            }
            if (settle > 0){ settle--; xlower_window(inwin); xflush(); }
            /* files dropped in by anything other than this menu still have to
               show up without restarting the desktop */
            if (++tick >= 5){
                tick = 0;
                if (scan_desktop()){ repaint_all(); xflush(); }
            }
            continue;
        }
        int t = ev[0] & 0x7F;
        if (t == 19 || t == 21){                       /* MapNotify / Reparent */
            /* something went on top: the input window has to go back under it,
               or the new window never sees another click */
            if (xg32(ev, 8) != inwin){ xlower_window(inwin); xflush(); }
            continue;
        }
        if (t == 2){                                   /* KeyPress */
            if (dopen && xg32(ev, 12) == dwin) dlg_key(ev);
            continue;
        }
        if (t == 33 && dopen && xg32(ev, 4) == dwin){  /* dialog closed by WM */
            dlg_close();
            continue;
        }
        if (t == 12){                                  /* Expose */
            uint32_t w = xg32(ev, 4);
            int x = xg16(ev, 8), y = xg16(ev, 10);
            int ew = xg16(ev, 12), eh = xg16(ev, 14);
            if (w == mwin){ paint_menu(); xflush(); }
            else if (w == swin){ paint_sub(); xflush(); }
            else if (dwin && w == dwin) dlg_paint();
            else {
                if (fx0 > fx1){ fx0 = x; fy0 = y; fx1 = x + ew; fy1 = y + eh; }
                else {
                    if (x < fx0) fx0 = x;
                    if (y < fy0) fy0 = y;
                    if (x + ew > fx1) fx1 = x + ew;
                    if (y + eh > fy1) fy1 = y + eh;
                }
            }
            continue;
        }
        if (t != 4 && t != 5 && t != 6) continue;
        int gx = (int16_t)xg16(ev, 20), gy = (int16_t)xg16(ev, 22);
        if (t == 4) on_button(gx, gy, ev[1]);
        else if (t == 5) on_release(gx, gy);
        else on_motion(gx, gy);
    }
    return 0;
}
