/* nxwarp - put the pointer at an exact spot on the screen.
 *
 * Used by the desktop's own scripts and by the test harness, which drives the
 * guest through the emulator's relative mouse and needs a way to land on a
 * pixel instead of approximating it.
 *
 *   nxwarp X Y
 */
#include "xlib.h"

static int num(const char *s){
    int v = 0;
    while (*s >= '0' && *s <= '9') v = v * 10 + (*s++ - '0');
    return v;
}

int main(int argc, char **argv){
    if (argc < 3) return 1;
    if (xopen() < 0) return 1;
    xwarp_pointer(X.root, num(argv[1]), num(argv[2]));
    xflush();
    return 0;
}
