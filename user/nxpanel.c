/* nxpanel - the Nex desktop panel.
 *
 * One flat bar along the bottom of the screen: start button, launchers, task
 * list, clock, session. Everything is drawn with core X primitives and 16x16
 * one-bit patterns, so there is no toolkit, no image decoding and no theme
 * file that can drift away from the code.
 *
 * The bar is a dock with a bottom strut, so the window manager keeps windows
 * above it. Its menu is an override-redirect popup that owns the pointer only
 * while it is open.
 */
#include "xlib.h"
#include "nxconf.h"

/* the height and the edge come from the settings file */
static int ph = 32;
static int ptop;                    /* 1 = panel on top, 0 = bottom */
#define PH        ph
#define MBTN      78            /* start button width */
#define LSTART    88            /* first launcher */
#define LSTEP     28            /* launcher pitch */
#define NLCH      4
#define CHIP_X0   206
#define MAXT      16
#define MENU_W    236
#define MENU_HDR  36
#define MENU_ITEM 24
#define MENU_SEP  7

#define XA_ATOM     4
#define XA_CARDINAL 6
#define XA_WINDOW   33

#define F_TEXT "-misc-fixed-medium-r-normal--13-120-75-75-c-70-iso8859-1"
#define F_BOLD "-misc-fixed-bold-r-normal--13-120-75-75-c-70-iso8859-1"
#define F_SMALL "-misc-fixed-medium-r-semicondensed--12-110-75-75-c-60-iso8859-1"

/* icons: '#' is ink, '.' is transparent ------------------------------------ */

static const char *IC_TERM[16] = {
    "................","................",".##############.",".#............#.",
    ".#.#..........#.",".#..#.........#.",".#...#........#.",".#..#.........#.",
    ".#.#..........#.",".#............#.",".#.......####.#.",".##############.",
    "................","................","................","................"
};
static const char *IC_EDIT[16] = {
    "................","................","...##########...","...#........#...",
    "...#.######.#...","...#........#...","...#.######.#...","...#........#...",
    "...#.######.#...","...#........#...","...##########...","................",
    "................","................","................","................"
};
static const char *IC_CALC[16] = {
    "................","................","..############..","..#..........#..",
    "..#.##.##.##.#..","..#..........#..","..#.##.##.##.#..","..#..........#..",
    "..#.##.##.##.#..","..#..........#..","..############..","................",
    "................","................","................","................"
};
static const char *IC_MON[16] = {
    "................","................",".##############.",".#............#.",
    ".#....######...#.",".#............#.",".#.####..####.#.",".#............#.",
    ".##############.","......####......","................","................",
    "................","................","................","................"
};
static const char *IC_CLK[16] = {
    "................",".....######.....","....#......#....","...#....#...#...",
    "...#....#...#...","...#....##..#...","...#........#...","....#......#....",
    ".....######.....","................","................","................",
    "................","................","................","................"
};
static const char *IC_PWR[16] = {
    ".......##.......",".......##.......",".....#.##.#.....","....#..##..#....",
    "...#........#...","...#........#...","...#........#...","....#......#....",
    ".....######.....","................","................","................",
    "................","................","................","................"
};

enum { N_TERM, N_EDIT, N_CALC, N_MON, N_CLK, N_PWR, NICON };

static uint32_t win, menu;
static uint32_t pbuf;                   /* panel backing pixmap */
static uint32_t gcT, gcB, gcS;          /* text, bold, small */
static int W, H;
static int hover = -2, mhover = -2, menu_open;
static int mx, my, mw, mh;

/* palette */
static uint32_t p_bg, p_edge, p_top, p_text, p_dim, p_faint, p_accent,
                p_chip, p_active, p_hover, p_menu, p_mline, p_mhover, p_white;

/* atoms */
static uint32_t A_CLIENT_LIST, A_ACTIVE, A_WM_NAME, A_NET_WM_NAME,
                A_WM_TYPE, A_TYPE_DOCK, A_STRUT, A_STRUT_PARTIAL,
                A_JWM_RESTART;


static uint32_t cc_key[96], cc_val[96];
static int cc_n;
static int cl(int v){ return v < 0 ? 0 : v > 255 ? 255 : v; }
static uint32_t col(int r, int g, int b){
    r = cl(r); g = cl(g); b = cl(b);
    uint32_t k = ((uint32_t)r << 16) | ((uint32_t)g << 8) | (uint32_t)b;
    for (int i = 0; i < cc_n; i++) if (cc_key[i] == k) return cc_val[i];
    uint32_t v = xalloc_color(r * 257, g * 257, b * 257);
    if (cc_n < 96){ cc_key[cc_n] = k; cc_val[cc_n] = v; cc_n++; }
    return v;
}

/* --- drawing primitives, all on the drawable being painted ---------------- */

static uint32_t dy;

static void fill(int x, int y, int w, int h, uint32_t c){
    if (w > 0 && h > 0) xfill_color(dy, gcT, c, x, y, w, h);
}
/* core text paints the cell background, so the caller passes what is behind */
static void txt(uint32_t gc, int x, int y, const char *s, int n,
                uint32_t fg, uint32_t bg){
    if (n <= 0) return;
    xset_colors(gc, fg, bg);
    xtext(dy, gc, x, y, s, n);
}
static void txt_fit(uint32_t gc, int x, int y, int adv, int maxw, const char *s,
                    uint32_t fg, uint32_t bg){
    int n = strlen(s), fit = maxw / adv;
    if (fit < 2) return;
    if (n <= fit){ txt(gc, x, y, s, n, fg, bg); return; }
    if (fit <= 3){ txt(gc, x, y, s, fit, fg, bg); return; }
    txt(gc, x, y, s, fit - 2, fg, bg);
    txt(gc, x + (fit - 2) * adv, y, "\x2e\x2e", 2, fg, bg);
}

/* An icon is a list of horizontal runs of ink, built once from the pattern.
   Drawing runs as one-pixel rectangles keeps the shape exact on any visual and
   needs no bitmaps, no stipple and no depth juggling. */
struct span { uint8_t y, x0, x1; };     /* x1 is exclusive */
static struct span icon_span[NICON][96];
static int icon_nspan[NICON];
static int icon_w[NICON];

static void build_icon(int idx, const char **art){
    int n = 0;
    for (int y = 0; y < 16 && n < 94; y++){
        int x = 0;
        while (x < 16 && n < 94){
            if (art[y][x] != '#'){ x++; continue; }
            int s = x;
            while (x < 16 && art[y][x] == '#') x++;
            icon_span[idx][n].y = (uint8_t)y;
            icon_span[idx][n].x0 = (uint8_t)s;
            icon_span[idx][n].x1 = (uint8_t)x;
            n++;
        }
    }
    icon_nspan[idx] = n;
    icon_w[idx] = 16;
}
static void draw_icon(int idx, int x, int y, uint32_t fg, uint32_t bg){
    fill(x, y, icon_w[idx], 16, bg);
    xset_colors(gcT, fg, fg);
    for (int i = 0; i < icon_nspan[idx]; i++)
        xfill_rect(dy, gcT, x + icon_span[idx][i].x0, y + icon_span[idx][i].y,
                   icon_span[idx][i].x1 - icon_span[idx][i].x0, 1);
}

/* the start mark: a filled disc with the letter cut out of it */
static void start_mark(int cx, int cy, int r, uint32_t disc, uint32_t ink){
    xset_colors(gcT, disc, disc);
    xarc(dy, gcT, cx - r, cy - r, r * 2, r * 2, 1);
    txt(gcB, cx - 3, cy + 5, "N", 1, ink, disc);
}

/* --- process launch ------------------------------------------------------- */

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

/* --- clock ---------------------------------------------------------------- */

static void civil(int t, int *Y, int *M, int *D, int *h, int *mi, int *wd){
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
    *Y = y + (m <= 2); *M = m; *D = d;
    *wd = (days + 4) % 7;
}

/* --- task list ------------------------------------------------------------ */

static uint32_t tasks[MAXT];
static char titles[MAXT][40];
static int ntask, active, task_dirty;

static void grab_title(int i, uint32_t w){
    uint8_t *d = 0; uint32_t n = 0;
    titles[i][0] = 0;
    if (xgetprop(w, A_NET_WM_NAME, 0, 64, &d, &n) == 8 && d && n){
        int l = n > 39 ? 39 : (int)n;
        memcpy(titles[i], d, l); titles[i][l] = 0;
    }
    free(d); d = 0; n = 0;
    if (!titles[i][0] && xgetprop(w, A_WM_NAME, 0, 64, &d, &n) == 8 && d && n){
        int l = n > 39 ? 39 : (int)n;
        memcpy(titles[i], d, l); titles[i][l] = 0;
    }
    free(d);
    if (!titles[i][0]) strcpy(titles[i], "window");
}

static void poll_tasks(void){
    uint8_t *d = 0; uint32_t n = 0;
    uint32_t old[MAXT];
    int oldn = ntask, olda = active;
    memcpy(old, tasks, sizeof tasks);
    ntask = 0;
    if (xgetprop(X.root, A_CLIENT_LIST, XA_WINDOW, 64, &d, &n) == 32 && d){
        int c = n > MAXT ? MAXT : (int)n;
        for (int i = 0; i < c; i++){
            uint32_t id = xg32(d, i * 4);
            if (id == win) continue;            /* the bar is not a task */
            tasks[ntask++] = id;
        }
    }
    free(d); d = 0; n = 0;
    active = -1;
    if (xgetprop(X.root, A_ACTIVE, XA_WINDOW, 1, &d, &n) == 32 && d && n)
        active = (int)xg32(d, 0);
    free(d);

    int same = (oldn == ntask && olda == active);
    for (int i = 0; same && i < ntask; i++) if (old[i] != tasks[i]) same = 0;
    if (same) return;
    for (int i = 0; i < ntask; i++){
        int keep = 0;
        for (int j = 0; j < oldn; j++) if (old[j] == tasks[i]){ keep = 1; break; }
        if (!keep) grab_title(i, tasks[i]);
    }
    task_dirty = 1;
}

/* --- layout --------------------------------------------------------------- */

static int task_w(int i){
    int n = (int)strlen(titles[i]);
    if (n > 18) n = 18;
    int w = 20 + n * 7;
    if (w > 164) w = 164;
    if (w < 54) w = 54;
    return w;
}
static int clock_right(void){ return W - 36; }
static int clock_w(void){ return 17 * 7; }
static void chip_rect(int i, int *x, int *w){
    int xx = CHIP_X0, x1 = clock_right() - clock_w() - 14;
    *x = 0; *w = 0;
    for (int k = 0; k <= i && k < ntask; k++){
        int ww = task_w(k);
        if (xx + ww > x1) ww = x1 - xx;
        if (k == i){ *x = xx; *w = ww > 0 ? ww : 0; return; }
        xx += ww + 4;
    }
}

static const struct { const char *label, *cmd; int kind; int icon; } ITEMS[] = {
    {"Terminal",          "/bin/xterm",               0, N_TERM},
    {"Text editor",       "/bin/xedit",               0, N_EDIT},
    {"Calculator",        "xcalc",                    0, N_CALC},
    {"Clock",             "/usr/bin/xclock -update 1", 0, N_CLK},
    {0, 0, -1, 0},
    {"System information","/bin/xterm -e /bin/sh -c fastfetch", 0, N_MON},
    {"Running processes", "/bin/xterm -e /bin/sh -c top",       0, N_MON},
    {"Memory usage",      "/bin/xterm -e /bin/sh -c free",      0, N_MON},
    {"Python 3",          "/bin/xterm -e /bin/sh -c python3",   0, N_TERM},
    {"Services",          "/bin/xterm -e /bin/sh -c rc-status", 0, N_MON},
    {"Network",           "/bin/xterm -e /bin/sh -c ifconfig",  0, N_MON},
    {0, 0, -1, 0},
    {"Settings",          "/bin/nxsettings",                   0, N_CLK},
    {"Restart window manager", 0, 1, N_CLK},
    {"Exit desktop",           0, 2, N_PWR},
};
#define NITEMS ((int)(sizeof ITEMS / sizeof ITEMS[0]))

/* --- panel painting ------------------------------------------------------- */

static void paint_panel(void){
    dy = pbuf;
    fill(0, 0, W, PH, p_bg);
    fill(0, 0, W, 1, p_top);
    fill(0, PH - 1, W, 1, p_edge);

    /* start button */
    if (hover == 0) fill(2, 3, MBTN - 4, PH - 6, p_hover);
    start_mark(20, PH / 2, 9, hover == 0 ? p_accent : p_accent, p_bg);
    txt(gcT, 36, PH / 2 + 5, "Menu", 4,
        hover == 0 ? p_white : p_text, hover == 0 ? p_hover : p_bg);

    /* launchers */
    static const int licon[NLCH] = {N_TERM, N_EDIT, N_CALC, N_MON};
    for (int i = 0; i < NLCH; i++){
        int x = LSTART + i * LSTEP;
        if (hover == 1 + i) fill(x, 4, LSTEP - 4, PH - 8, p_hover);
        draw_icon(licon[i], x + 4, (PH - 16) / 2,
                  hover == 1 + i ? p_white : p_dim,
                  hover == 1 + i ? p_hover : p_bg);
    }
    fill(CHIP_X0 - 10, 7, 1, PH - 14, p_edge);

    /* task chips */
    for (int i = 0; i < ntask; i++){
        int x, w;
        chip_rect(i, &x, &w);
        if (w < 26) break;
        int on = (int)tasks[i] == active;
        uint32_t bg = on ? p_active : p_chip;
        if (hover == 10 + i) bg = on ? p_active : p_hover;
        fill(x, 5, w, PH - 10, bg);
        if (on) fill(x, PH - 7, w, 2, p_accent);
        txt_fit(gcT, x + 9, PH / 2 + 5, 7, w - 16, titles[i],
                on ? p_white : p_dim, bg);
    }

    /* clock: date in the dim colour, time in the bright one */
    int t = time(), Y, M, D, hh, mi, wd;
    civil(t, &Y, &M, &D, &hh, &mi, &wd);
    static const char *wdn[7] = {"Sun","Mon","Tue","Wed","Thu","Fri","Sat"};
    static const char *mn[12] = {"Jan","Feb","Mar","Apr","May","Jun",
                                 "Jul","Aug","Sep","Oct","Nov","Dec"};
    char date[16], tm[8];
    snprintf(date, sizeof date, "%s %02d %s", wdn[wd % 7], D, mn[(M - 1) % 12]);
    snprintf(tm, sizeof tm, "%02d:%02d", hh, mi);
    int xr = clock_right();
    txt(gcS, xr - 40, PH / 2 + 5, tm, 5, p_text, p_bg);
    txt(gcS, xr - clock_w(), PH / 2 + 5, date, 10, p_faint, p_bg);

    /* session button */
    int px = W - 28;
    if (hover == 6) fill(px + 2, 4, 24, PH - 8, p_hover);
    draw_icon(N_PWR, px + 6, (PH - 16) / 2, hover == 6 ? p_white : p_faint,
              hover == 6 ? p_hover : p_bg);
    xcopy_area(win, gcT, pbuf, 0, 0, W, PH, 0, 0);
}

/* --- menu ----------------------------------------------------------------- */

static int menu_height(void){
    int h = MENU_HDR + 5;
    for (int i = 0; i < NITEMS; i++) h += ITEMS[i].kind < 0 ? MENU_SEP : MENU_ITEM;
    return h + 3;
}
static void menu_geometry(void){
    mw = MENU_W;
    mh = menu_height();
    mx = 4;
    my = ptop ? PH + 4 : H - PH - mh - 4;
    if (my < 0) my = 0;
    if (my + mh > H) my = H - mh;
}
static int menu_hit(int x, int y){
    if (x < 0 || x >= mw || y < 0 || y >= mh) return -2;
    int yy = MENU_HDR;
    for (int i = 0; i < NITEMS; i++){
        int h = ITEMS[i].kind < 0 ? MENU_SEP : MENU_ITEM;
        if (y >= yy && y < yy + h) return ITEMS[i].kind < 0 ? -1 : i;
        yy += h;
    }
    return -1;
}

static void paint_menu(void){
    dy = menu;
    fill(0, 0, mw, mh, p_menu);
    fill(0, 0, 3, mh, p_accent);
    fill(0, 0, mw, 1, p_mline);
    fill(0, mh - 1, mw, 1, p_edge);
    xset_colors(gcT, p_mline, p_mline);
    xdraw_rect(dy, gcT, 0, 0, mw - 1, mh - 1);

    txt(gcB, 16, 22, "Nex", 3, p_white, p_menu);
    txt(gcS, 40, 22, "desktop 0.1", 11, p_faint, p_menu);

    int yy = MENU_HDR;
    for (int i = 0; i < NITEMS; i++){
        if (ITEMS[i].kind < 0){
            fill(10, yy + MENU_SEP / 2, mw - 22, 1, p_mline);
            yy += MENU_SEP;
            continue;
        }
        int on = (mhover == i);
        if (on){
            fill(3, yy, mw - 6, MENU_ITEM, p_mhover);
            fill(3, yy, 2, MENU_ITEM, p_accent);
        }
        draw_icon(ITEMS[i].icon, 16, yy + (MENU_ITEM - 16) / 2,
                  on ? p_accent : p_dim, on ? p_mhover : p_menu);
        txt(gcT, 40, yy + 16, ITEMS[i].label, strlen(ITEMS[i].label),
            on ? p_white : p_text, on ? p_mhover : p_menu);
        yy += MENU_ITEM;
    }
}

static void menu_do(int i){
    if (i < 0 || i >= NITEMS || ITEMS[i].kind < 0) return;
    if (ITEMS[i].kind == 0) spawn(ITEMS[i].cmd);
    else if (ITEMS[i].kind == 1){
        uint32_t d[5] = {0, 0, 0, 0, 0};
        xsend_msg(X.root, X.root, A_JWM_RESTART, 0x180000, d);
    } else spawn("killall Xfbdev");
}

static void open_menu(void){
    if (menu_open) return;
    menu_geometry();
    if (!menu)
        menu = xcreate_popup(X.root, mx, my, mw, mh, p_menu,
                             ExposureMask | ButtonPressMask | PointerMotionMask);
    xmove_resize(menu, mx, my, mw, mh);
    xmap(menu);
    xraise_window(menu);
    menu_open = 1;
    mhover = -1;
    paint_menu();
    xflush();
    /* hold the pointer for as long as the menu is up: a click outside it
       then arrives here and closes it instead of landing underneath */
    xgrab_pointer(menu, ButtonPressMask | ButtonReleaseMask | PointerMotionMask);
    xflush();
}
static void close_menu(void){
    if (!menu_open) return;
    menu_open = 0;
    mhover = -1;
    xunmap(menu);
    xungrab_pointer();
    xflush();
}

/* --- events --------------------------------------------------------------- */

static int panel_hit(int x, int y){
    if (y < 0 || y >= PH) return -9;
    if (x < MBTN) return 0;
    for (int i = 0; i < NLCH; i++){
        int lx = LSTART + i * LSTEP;
        if (x >= lx && x < lx + LSTEP - 4) return 1 + i;
    }
    if (x >= W - 28) return 6;
    for (int i = 0; i < ntask; i++){
        int cx, cw;
        chip_rect(i, &cx, &cw);
        if (cw < 26) break;
        if (x >= cx && x < cx + cw) return 10 + i;
    }
    return -1;
}

static void activate(int i){
    if (i < 0 || i >= ntask) return;
    uint32_t d[5] = {2, 0, 0, 0, 0};
    xsend_msg(X.root, tasks[i], A_ACTIVE, 0x180000, d);
}

static void press_panel(int x, int y, int button){
    int h = panel_hit(x, y);
    if (button == 3){ open_menu(); return; }
    if (h == 0 || h == 6) open_menu();
    else if (h >= 1 && h <= NLCH){
        static const char *cmd[NLCH] = {"/bin/xterm", "/bin/xedit", "xcalc",
                                        "/bin/xterm -e top"};
        spawn(cmd[h - 1]);
    } else if (h >= 10) activate(h - 10);
}

static void run(void){
    int lastt = -1, lastpoll = -1;
    for (;;){
        uint8_t ev[32];
        int r = xnext_event(ev, 200);
        if (r < 0) break;
        if (r > 0){
            int t = ev[0] & 0x7F;
            if (t == 12){                                   /* Expose */
                if (xg32(ev, 4) == menu) paint_menu(); else paint_panel();
                xflush();
                continue;
            }
            if (t == 4){                                    /* ButtonPress */
                uint32_t ew = xg32(ev, 12);                 /* window it came from */
                int x = (int16_t)xg16(ev, 24), y = (int16_t)xg16(ev, 26);
                if (ew == menu){
                    int it = menu_hit(x, y);
                    if (it >= 0){ close_menu(); menu_do(it); }
                    else close_menu();          /* click outside the popup */
                    xflush();
                    continue;
                }
                if (menu_open){ close_menu(); paint_panel(); xflush(); continue; }
                if (ew == win){
                    press_panel(x, y, ev[1]);
                    paint_panel(); xflush();
                }
                continue;
            }
            if (t == 6){                                    /* MotionNotify */
                int x = (int16_t)xg16(ev, 24), y = (int16_t)xg16(ev, 26);
                if (xg32(ev, 12) == X.root) continue;
                if (menu_open){
                    int it = menu_hit(x, y);
                    if (it != mhover){ mhover = it < 0 ? -1 : it; paint_menu(); xflush(); }
                } else {
                    int h = panel_hit(x, y);
                    if (h < 0) h = -1;
                    if (h != hover){ hover = h; paint_panel(); xflush(); }
                }
                continue;
            }
        }
        int now = time();
        /* the clock only resolves to the minute, so the strip is redrawn when
           the minute flips, not on every pass */
        if (now / 60 != lastt / 60){ lastt = now; paint_panel(); xflush(); }
        if (now != lastpoll){
            lastpoll = now;
            poll_tasks();
            if (task_dirty){ task_dirty = 0; paint_panel(); xflush(); }
        }
    }
}

int main(int argc, char **argv){
    (void)argc; (void)argv;
    if (xopen() < 0){ fprintf(2, "nxpanel: cannot connect to X server\n"); return 1; }
    W = X.w ? X.w : 1024;
    H = X.h ? X.h : 768;

    p_bg      = col(23, 26, 31);
    p_top     = col(41, 46, 54);
    p_edge    = col(13, 15, 18);
    p_text    = col(198, 208, 221);
    p_dim     = col(142, 154, 170);
    p_faint   = col(104, 116, 132);
    p_accent  = col(74, 158, 216);
    p_chip    = col(33, 38, 45);
    p_active  = col(42, 50, 60);
    p_hover   = col(41, 47, 55);
    p_menu    = col(27, 31, 37);
    p_mline   = col(52, 59, 69);
    p_mhover  = col(41, 48, 58);
    p_white   = col(238, 243, 249);

    A_CLIENT_LIST   = xintern("_NET_CLIENT_LIST");
    A_ACTIVE        = xintern("_NET_ACTIVE_WINDOW");
    A_WM_NAME       = xintern("WM_NAME");
    A_NET_WM_NAME   = xintern("_NET_WM_NAME");
    A_WM_TYPE       = xintern("_NET_WM_WINDOW_TYPE");
    A_TYPE_DOCK     = xintern("_NET_WM_WINDOW_TYPE_DOCK");
    A_STRUT         = xintern("_NET_WM_STRUT");
    A_STRUT_PARTIAL = xintern("_NET_WM_STRUT_PARTIAL");
    A_JWM_RESTART   = xintern("_JWM_RESTART");

    struct nxconf cfg;
    nxconf_load(&cfg);
    ph = cfg.panelh;
    ptop = !cfg.panelpos;
    int py = ptop ? 0 : H - PH;

    win = xcreate_window(X.root, 0, py, W, PH, p_bg,
                         ExposureMask | ButtonPressMask | PointerMotionMask);
    /* the strip is composed off-screen and copied in one go; painting the
       window directly strobes the whole panel on every clock tick */
    pbuf = xcreate_pixmap(win, W, PH, X.depth ? X.depth : 24);
    gcT = xcreate_gc(win, p_text, p_bg); xset_font(gcT, F_TEXT);
    gcB = xcreate_gc(win, p_white, p_bg); xset_font(gcB, F_BOLD);
    gcS = xcreate_gc(win, p_dim, p_bg); xset_font(gcS, F_SMALL);

    for (int i = 0; i < NICON; i++){
        const char **art = i == N_TERM ? IC_TERM : i == N_EDIT ? IC_EDIT :
                           i == N_CALC ? IC_CALC : i == N_MON  ? IC_MON  :
                           i == N_CLK  ? IC_CLK  : IC_PWR;
        build_icon(i, art);
    }

    /* dock plus a strut on whichever edge it sits on, set before map or the
       window manager frames us */
    uint32_t ty[1] = {A_TYPE_DOCK};
    xset_prop32(win, A_WM_TYPE, XA_ATOM, ty, 1);
    uint32_t st[12] = {0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0};
    st[ptop ? 2 : 3] = (uint32_t)PH;
    st[ptop ? 6 : 11] = (uint32_t)(W - 1);
    xset_prop32(win, A_STRUT_PARTIAL, XA_CARDINAL, st, 12);
    uint32_t st4[4] = {0, 0, 0, 0};
    st4[ptop ? 2 : 3] = (uint32_t)PH;
    xset_prop32(win, A_STRUT, XA_CARDINAL, st4, 4);
    xset_normal_hints(win, 0, py, W, PH);
    xset_no_input(win);

    xmap(win);
    xselect_input(X.root, ButtonPressMask);
    xflush();

    poll_tasks();
    paint_panel();
    xflush();
    run();
    return 0;
}
