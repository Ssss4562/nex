/* nxstack - print the root's children from bottom to top.
 *
 * A desktop that listens through an input-only child has exactly one thing to
 * get wrong: where that child sits in the stack. This prints the answer, with
 * each window's class and name when it has one.
 *
 *   nxstack
 */
#include "xlib.h"

static void prop(uint32_t w, uint32_t atom, const char *tag){
    uint8_t *d = 0; uint32_t n = 0;
    if (xgetprop(w, atom, 0, 64, &d, &n) != 8 || !d) return;
    printf("%s=%.*s ", tag, (int)n, (char *)d);
    free(d);
}

int main(int argc, char **argv){
    (void)argc; (void)argv;
    if (xopen() < 0) return 1;
    uint32_t root = 0, parent = 0, *kids = 0, n = 0;
    if (xquery_tree(X.root, &root, &parent, &kids, &n) < 0) return 1;
    uint32_t wm_class = xintern("WM_CLASS");
    for (uint32_t i = 0; i < n; i++){
        uint32_t w = kids[i];
        printf("%3u 0x%08x ", i, w);
        prop(w, 39, "name");          /* WM_NAME */
        prop(w, wm_class, "class");
        printf("\n");
    }
    free(kids);
    return 0;
}
