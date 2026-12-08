/* nxpos - print pointer position to the console whenever it moves.
 *
 * The test harness drives the emulator through a relative mouse, which is
 * lossy, so it needs the real position back from the server rather than a
 * guess from a screen dump. One line per change:
 *
 *   POS x y
 *
 * Started in the background before the desktop; the log it writes is the
 * console, which the emulator captures on the serial port.
 */
#include "xlib.h"

static void out(const char *s, int n){ write(1, s, n); }

int main(int argc, char **argv){
    (void)argc; (void)argv;
    if (xopen() < 0) return 1;
    int px = -1, py = -1;
    uint8_t ev[32];
    out("POSREADY\n", 9);
    for (;;){
        int x = 0, y = 0;
        if (xquery_pointer(X.root, &x, &y) == 0 && (x != px || y != py)){
            px = x; py = y;
            char b[48];
            int n = 0;
            b[n++] = 'P'; b[n++] = 'O'; b[n++] = 'S'; b[n++] = ' ';
            if (x == 0) b[n++] = '0';
            else { char t[12]; int c = 0; int v = x; while (v){ t[c++] = '0' + v % 10; v /= 10; } while (c) b[n++] = t[--c]; }
            b[n++] = ' ';
            if (y == 0) b[n++] = '0';
            else { char t[12]; int c = 0; int v = y; while (v){ t[c++] = '0' + v % 10; v /= 10; } while (c) b[n++] = t[--c]; }
            b[n++] = '\n';
            out(b, n);
        }
        /* no timer syscall exposed: an empty select poll is the sleep */
        if (xnext_event(ev, 60) < 0) break;
    }
    return 0;
}
