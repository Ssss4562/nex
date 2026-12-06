/* Memory probe: how large an allocation can this guest hand to a musl static binary?
   Prints one line per size so the failure threshold is visible on the console. */
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <errno.h>

int main(void){
    static const size_t sizes[] = { 4096, 65536, 131072, 262144, 524288, 786676, 1048576, 4194304 };
    for (unsigned i = 0; i < sizeof sizes / sizeof sizes[0]; i++){
        errno = 0;
        void *p = malloc(sizes[i]);
        printf("malloc %8u -> %p errno=%d\n", (unsigned)sizes[i], p, errno);
        if (p){
            memset(p, 0xA5, sizes[i]);       /* touch every page so the mapping is real */
            free(p);
        }
        fflush(stdout);
    }
    return 0;
}
