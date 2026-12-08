/* nxwall - the Nex desktop background.
 *
 * The image is painted once into a server-side pixmap and that pixmap is set as
 * the root background. The process then stays resident and re-blits the pixmap
 * whenever the root is exposed, so dragging a window leaves no trail behind it.
 *
 * Composition: a near-black vertical gradient, one soft pool of light low on
 * the right, and a small mark in the corner. That is all - a wallpaper that
 * gets out of the way of the windows on top of it.
 */
#include "xlib.h"

#define F_WORD "-misc-fixed-medium-r-normal--13-120-75-75-c-70-iso8859-1"
#define F_SUB  "-misc-fixed-medium-r-semicondensed--12-110-75-75-c-60-iso8859-1"

static uint32_t pm, gc, gcW, gcS;
static int W, H;

static uint32_t cc_key[128], cc_val[128];
static int cc_n;
static int cl(int v){ return v < 0 ? 0 : v > 255 ? 255 : v; }
static uint32_t col(int r, int g, int b){
    r = cl(r); g = cl(g); b = cl(b);
    uint32_t k = ((uint32_t)r << 16) | ((uint32_t)g << 8) | (uint32_t)b;
    for (int i = 0; i < cc_n; i++) if (cc_key[i] == k) return cc_val[i];
    uint32_t v = xalloc_color(r * 257, g * 257, b * 257);
    if (cc_n < 128){ cc_key[cc_n] = k; cc_val[cc_n] = v; cc_n++; }
    return v;
}

/* ---- the gradient, sampled per row -------------------------------------- */

static void base_rgb(int y, int *r, int *g, int *b){
    if (y < 0) y = 0; if (y >= H) y = H - 1;
    int t = y * 256 / (H > 1 ? H - 1 : 1);      /* 0 at top, 256 at bottom */
    *r = 22 - 9 * t / 256;
    *g = 27 - 11 * t / 256;
    *b = 34 - 13 * t / 256;
}
static void glow_rgb(int y, int lift, int *r, int *g, int *b){
    base_rgb(y, r, g, b);
    *r += lift; *g += lift + lift / 4; *b += lift * 2;
}

/* ---- painting ------------------------------------------------------------ */

static void fill(int x, int y, int w, int h, uint32_t c){
    if (w > 0 && h > 0) xfill_color(pm, gc, c, x, y, w, h);
}

static void paint(void){
    /* base: one fill per scanline keeps the steps invisible */
    for (int y = 0; y < H; y++){
        int r, g, b; base_rgb(y, &r, &g, &b);
        fill(0, y, W, 1, col(r, g, b));
    }

    /* a pool of light low on the right - concentric filled circles from the
       outside in, so the last circle drawn owns the middle */
    int cx = W * 21 / 20, cy = H * 5 / 4;
    int R = H * 23 / 10;
    if (R < 64) R = 64;
    for (int rad = R; rad > 0; rad -= 9){
        int t = rad * 256 / R;                 /* 256 at the rim, 0 in core */
        int lift = (256 - t) * (256 - t) / 2600;   /* ~25 at the core, 0 outside */
        if (lift < 1) continue;
        int r, g, b; glow_rgb(cy - rad, lift, &r, &g, &b);
        xset_colors(gc, col(r, g, b), col(r, g, b));
        xarc(pm, gc, cx - rad, cy - rad, rad * 2, rad * 2, 1);
    }

    /* corner mark: small, quiet, out of the way */
    int by = H - 30;
    xset_colors(gc, col(38, 46, 58), col(38, 46, 58));
    xfill_rect(pm, gc, 22, by - 12, 26, 1);
    xset_colors(gcW, col(122, 136, 154), col(58, 68, 82));
    xtext(pm, gcW, 22, by + 4, "Nex", 3);
    xset_colors(gcS, col(72, 84, 100), col(40, 48, 60));
    xtext(pm, gcS, 48, by + 3, "0.1", 3);
}

int main(int argc, char **argv){
    (void)argc; (void)argv;
    if (xopen() < 0){ fprintf(2, "nxwall: cannot connect to X server\n"); return 1; }
    W = X.w ? X.w : 1024;
    H = X.h ? X.h : 768;

    int depth = X.depth ? X.depth : 24;
    pm = xcreate_pixmap(X.root, W, H, depth);
    gc = xcreate_gc(pm, 0, 0);
    gcW = xcreate_gc(pm, 0, 0); xset_font(gcW, F_WORD);
    gcS = xcreate_gc(pm, 0, 0); xset_font(gcS, F_SUB);

    paint();
    xset_root_pixmap(pm);
    xselect_input(X.root, ExposureMask);
    xclear(X.root);
    xflush();

    /* stay resident: on every expose, put the pixmap back on the root */
    for (;;){
        uint8_t ev[32];
        int r = xnext_event(ev, 400);
        if (r < 0) break;
        if (r > 0 && (ev[0] & 0x7F) == 12){
            xcopy_area(X.root, gc, pm, 0, 0, W, H, 0, 0);
            xflush();
        }
    }
    return 0;
}
