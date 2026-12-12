/* nxsettings - the Nex settings window.
 *
 * Wallpaper, icon-label size, panel edge and panel height. Every control is
 * a rectangle drawn with core X primitives and hit-tested by hand; the
 * result goes into /root/.nex/desktop.conf and the desktop is restarted so
 * the change is real, not a preview.
 */
#include "xlib.h"
#include "nxconf.h"

#define CW 660
#define CH 476

#define F_TEXT "-misc-fixed-medium-r-normal--13-120-75-75-c-70-iso8859-1"
#define F_BOLD "-misc-fixed-bold-r-normal--13-120-75-75-c-70-iso8859-1"
#define F_LAB  "-misc-fixed-bold-r-normal--14-130-75-75-c-70-iso8859-1"
#define F_SML  "-misc-fixed-medium-r-semicondensed--12-110-75-75-c-60-iso8859-1"

static const int WALL_TOP[4][3] = {
    {22, 27, 34}, {14, 22, 40}, {29, 29, 31}, {18, 30, 26}
};
static const int WALL_BOT[4][3] = {
    {12, 15, 20}, {7, 11, 23}, {15, 15, 17}, {9, 18, 15}
};
static const char *WALL_NAME[4] = { "Slate", "Abyss", "Graphite", "Moss" };

static const int PANEL_H[3] = { 28, 32, 40 };
static const char *PANEL_HN[3] = { "Compact", "Normal", "Large" };

static uint32_t win, buf, gc, gcB, gcL, gcS;
static uint32_t c_bg, c_panel, c_edge, c_text, c_dim, c_faint, c_white,
                c_accent, c_hover, c_sel, c_btn;
static struct nxconf cfg;

/* ---- rectangles ---------------------------------------------------------- */

struct rect { int x, y, w, h; };
static struct rect R_WALL[4], R_FONT[3], R_POS[2], R_PH[3], R_APPLY, R_CLOSE;
static int hover = -1;                 /* flat id of the hovered control */

enum {
    ID_WALL = 100, ID_FONT = 200, ID_POS = 300, ID_PH = 400, ID_APPLY = 500,
    ID_CLOSE = 501
};

static void layout(void){
    for (int i = 0; i < 4; i++)
        R_WALL[i] = (struct rect){ 26 + i * 150, 92, 138, 64 };
    for (int i = 0; i < 3; i++)
        R_FONT[i] = (struct rect){ 26 + i * 118, 202, 106, 32 };
    for (int i = 0; i < 2; i++)
        R_POS[i] = (struct rect){ 26 + i * 118, 292, 106, 32 };
    for (int i = 0; i < 3; i++)
        R_PH[i] = (struct rect){ 26 + i * 118, 336, 106, 32 };
    R_APPLY = (struct rect){ 26, 410, 250, 38 };
    R_CLOSE = (struct rect){ 292, 410, 110, 38 };
}
static int in_rect(struct rect r, int x, int y){
    return x >= r.x && x < r.x + r.w && y >= r.y && y < r.y + r.h;
}
static int hit(int x, int y){
    for (int i = 0; i < 4; i++) if (in_rect(R_WALL[i], x, y)) return ID_WALL + i;
    for (int i = 0; i < 3; i++) if (in_rect(R_FONT[i], x, y)) return ID_FONT + i;
    for (int i = 0; i < 2; i++) if (in_rect(R_POS[i], x, y)) return ID_POS + i;
    for (int i = 0; i < 3; i++) if (in_rect(R_PH[i], x, y)) return ID_PH + i;
    if (in_rect(R_APPLY, x, y)) return ID_APPLY;
    if (in_rect(R_CLOSE, x, y)) return ID_CLOSE;
    return -1;
}

/* ---- drawing helpers ----------------------------------------------------- */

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
static void fill(int x, int y, int w, int h, uint32_t c){
    if (w > 0 && h > 0) xfill_color(buf, gc, c, x, y, w, h);
}
static void box(int x, int y, int w, int h, uint32_t c){
    xset_colors(gc, c, c);
    xdraw_rect(buf, gc, x, y, w, h);
}
static void text(uint32_t g, int x, int y, const char *s, uint32_t fg, uint32_t bg){
    xset_colors(g, fg, bg);
    xtext(buf, g, x, y, s, strlen(s));
}

/* ---- painting ------------------------------------------------------------ */

/* one CopyArea from the composed frame; the window itself never sees a
   partial paint */
static void present(void){
    xcopy_area(win, gc, buf, 0, 0, CW, CH, 0, 0);
}

static void paint_wall_swatch(int i){
    struct rect r = R_WALL[i];
    for (int y = 0; y < r.h; y++){
        int t = y * 256 / (r.h - 1);
        int cr = WALL_TOP[i][0] + (WALL_BOT[i][0] - WALL_TOP[i][0]) * t / 256;
        int cg = WALL_TOP[i][1] + (WALL_BOT[i][1] - WALL_TOP[i][1]) * t / 256;
        int cb = WALL_TOP[i][2] + (WALL_BOT[i][2] - WALL_TOP[i][2]) * t / 256;
        /* the same light pool the desktop paints, shrunk to the swatch */
        int gx = r.w + r.w / 6, gy = r.h + r.h / 4, R = r.h * 3;
        int dx = (r.w / 2) - gx, dy = y - gy;
        int d = 0; while ((d + 1) * (d + 1) <= dx * dx + dy * dy) d++;
        if (d < R){
            int lift = (256 - d * 256 / R); lift = lift * lift / 2600;
            cr += lift; cg += lift / 2; cb += lift * 2;
        }
        fill(r.x, r.y + y, r.w, 1, col(cr, cg, cb));
    }
    int on = (cfg.wall == i);
    /* a two-icon mock over a sliver of panel: a wallpaper preview reads better
       than a letter pair, and it needs no text background to match the
       gradient underneath */
    int pb = r.h / 7;
    fill(r.x + 1, r.y + r.h - pb - 1, r.w - 2, pb, col(22, 26, 33));
    fill(r.x + 1, r.y + r.h - pb - 1, r.w - 2, 1, col(58, 66, 78));
    int ic = r.h / 6;
    fill(r.x + 12, r.y + 12, ic, ic, col(74, 158, 216));
    fill(r.x + 12 + ic + 8, r.y + 12, ic, ic, col(150, 162, 176));
    box(r.x, r.y, r.w, r.h, on ? c_accent : c_edge);
    if (on) box(r.x - 1, r.y - 1, r.w + 2, r.h + 2, c_accent);
    text(gcS, r.x, r.y + r.h + 16, WALL_NAME[i],
         on ? c_white : c_dim, c_bg);
}

static void paint_chip(struct rect r, const char *label, int on, int id){
    int hot = (hover == id);
    fill(r.x, r.y, r.w, r.h, on ? c_sel : hot ? c_hover : c_btn);
    box(r.x, r.y, r.w, r.h, on ? c_accent : c_edge);
    int tw = strlen(label) * 7;
    text(gc, r.x + (r.w - tw) / 2, r.y + r.h / 2 + 5, label,
         on ? c_white : c_text, on ? c_sel : hot ? c_hover : c_btn);
}

static void section(int y, const char *label){
    text(gcS, 26, y, label, c_faint, c_bg);
    fill(26 + strlen(label) * 7 + 10, y - 4, CW - 52 - strlen(label) * 7 - 10, 1, c_edge);
}

static void paint(void){
    fill(0, 0, CW, CH, c_bg);
    fill(0, 0, CW, 3, c_accent);
    fill(0, 3, CW, 56, c_panel);
    fill(0, 59, CW, 1, c_edge);
    text(gcB, 26, 32, "Settings", c_white, c_panel);
    text(gcS, 26, 50, "appearance, panel and desktop", c_faint, c_panel);
    text(gcS, CW - 26 - 33, 46, "Nex 0.1", c_faint, c_panel);

    section(84, "WALLPAPER");
    for (int i = 0; i < 4; i++) paint_wall_swatch(i);

    section(186, "ICON LABELS");
    for (int i = 0; i < 3; i++){
        static const char *n[3] = { "Small", "Medium", "Large" };
        paint_chip(R_FONT[i], n[i], cfg.fontsize == i, ID_FONT + i);
    }
    text(gcS, 380, 222, "white, bold, one line under the icon", c_faint, c_bg);

    section(276, "PANEL");
    paint_chip(R_POS[0], "Top", cfg.panelpos == 0, ID_POS + 0);
    paint_chip(R_POS[1], "Bottom", cfg.panelpos == 1, ID_POS + 1);
    for (int i = 0; i < 3; i++)
        paint_chip(R_PH[i], PANEL_HN[i], cfg.panelh == PANEL_H[i], ID_PH + i);

    section(392, "APPLY");
    int ah = (hover == ID_APPLY);
    fill(R_APPLY.x, R_APPLY.y, R_APPLY.w, R_APPLY.h, ah ? c_accent : c_btn);
    box(R_APPLY.x, R_APPLY.y, R_APPLY.w, R_APPLY.h, ah ? c_white : c_accent);
    text(gc, R_APPLY.x + 16, R_APPLY.y + 24, "Apply and restart desktop",
         ah ? c_white : c_white, ah ? c_accent : c_btn);
    int ch = (hover == ID_CLOSE);
    fill(R_CLOSE.x, R_CLOSE.y, R_CLOSE.w, R_CLOSE.h, ch ? c_hover : c_btn);
    box(R_CLOSE.x, R_CLOSE.y, R_CLOSE.w, R_CLOSE.h, c_edge);
    text(gc, R_CLOSE.x + 24, R_CLOSE.y + 24, "Close",
         ch ? c_white : c_dim, ch ? c_hover : c_btn);

    text(gcS, 26, CH - 14, "/root/.nex/desktop.conf  -  the desktop reads it at start-up",
         c_faint, c_bg);
}

/* ---- actions ------------------------------------------------------------- */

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

static void apply(void){
    nxconf_save(&cfg);
    /* the desktop repaints its wallpaper and the panel re-reads its edge, so
       both are restarted rather than half-updated in place */
    spawn("killall nxdesk; killall nxpanel; sleep 1; "
          "/bin/nxdesk >/tmp/nxdesk.log 2>&1 & "
          "/bin/nxpanel >/tmp/nxpanel.log 2>&1 &");
}

/* ---- main ---------------------------------------------------------------- */

int main(int argc, char **argv){
    (void)argc; (void)argv;
    if (xopen() < 0){ fprintf(2, "nxsettings: cannot connect to X server\n"); return 1; }
    nxconf_load(&cfg);

    c_bg      = col(24, 28, 34);
    c_panel   = col(31, 36, 44);
    c_edge    = col(52, 59, 69);
    c_text    = col(206, 214, 226);
    c_dim     = col(150, 160, 174);
    c_faint   = col(112, 122, 136);
    c_white   = col(240, 245, 251);
    c_accent  = col(74, 158, 216);
    c_hover   = col(44, 51, 61);
    c_sel     = col(38, 66, 90);
    c_btn     = col(36, 41, 50);

    win = xcreate_window(X.root, (X.w - CW) / 2, (X.h - CH) / 2, CW, CH, c_bg,
                         ExposureMask | ButtonPressMask | PointerMotionMask);
    xset_title(win, "Nex Settings");
    xset_delete_protocol(win);
    /* every frame is composed into an off-screen pixmap and blitted in one
       CopyArea: drawing straight to the window makes the whole dialog flash
       white-grey every time the window manager hands it an Expose, which is
       what happens on every step of a drag */
    buf = xcreate_pixmap(win, CW, CH, X.depth ? X.depth : 24);
    gc  = xcreate_gc(buf, c_text, c_bg);  xset_font(gc, F_TEXT);
    gcB = xcreate_gc(buf, c_white, c_bg); xset_font(gcB, F_BOLD);
    gcL = xcreate_gc(buf, c_white, c_bg); xset_font(gcL, F_LAB);
    gcS = xcreate_gc(buf, c_faint, c_bg); xset_font(gcS, F_SML);

    layout();
    xmap(win);
    paint(); present();
    xflush();

    for (;;){
        uint8_t ev[32];
        int r = xnext_event(ev, 500);
        if (r < 0) break;
        if (r == 0) continue;
        int t = ev[0] & 0x7F;
        if (t == 12){
            if (xg32(ev, 4) == win){ paint(); present(); xflush(); }
            continue;
        }
        if (t == 33 && ev[1] == 32){        /* WM_DELETE_WINDOW */
            xunmap(win);
            xflush();
            return 0;
        }
        if (t == 4 && xg32(ev, 12) == win){
            int x = (int16_t)xg16(ev, 24), y = (int16_t)xg16(ev, 26);
            int id = hit(x, y);
            if (id >= ID_WALL && id < ID_WALL + 4) cfg.wall = id - ID_WALL;
            else if (id >= ID_FONT && id < ID_FONT + 3) cfg.fontsize = id - ID_FONT;
            else if (id >= ID_POS && id < ID_POS + 2) cfg.panelpos = id - ID_POS;
            else if (id >= ID_PH && id < ID_PH + 3) cfg.panelh = PANEL_H[id - ID_PH];
            else if (id == ID_APPLY) apply();
            else if (id == ID_CLOSE){
                /* take the window down before leaving: relying on process exit
                   to close the display leaves the frame on screen until the
                   connection is reaped */
                xunmap(win);
                xflush();
                return 0;
            }
            paint(); present(); xflush();
            continue;
        }
        if (t == 6 && xg32(ev, 12) == win){
            int x = (int16_t)xg16(ev, 24), y = (int16_t)xg16(ev, 26);
            int id = hit(x, y);
            if (id != hover){ hover = id; paint(); present(); xflush(); }
        }
    }
    return 0;
}
