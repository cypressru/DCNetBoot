/* Host-side conformance test for pop_blake2s.
 * Usage: test_blake2s <len>...  -- prints "<len> <hex digest>" per length. */
#include "../common/pop_blake2s.h"
#include <stdio.h>
#include <string.h>
#include <stdlib.h>

int main(int argc, char **argv) {
    /* Each arg is a length; hash a deterministic pattern of that many bytes. */
    for(int a = 1; a < argc; a++) {
        size_t n = (size_t)strtoul(argv[a], NULL, 10);
        unsigned char *buf = malloc(n ? n : 1);
        for(size_t i = 0; i < n; i++) buf[i] = (unsigned char)(i * 31 + 7);

        unsigned char out[32];
        pop_blake2s(buf, n, out);
        printf("%zu ", n);
        for(int i = 0; i < 32; i++) printf("%02x", out[i]);
        printf("\n");

        /* Re-hash in odd chunk sizes to exercise partial buffers. */
        pop_blake2s_t ctx;
        pop_blake2s_init(&ctx);
        size_t off = 0, step = 1;
        while(off < n) {
            size_t k = step; if(k > n - off) k = n - off;
            pop_blake2s_update(&ctx, buf + off, k);
            off += k; step = step * 2 + 1; if(step > 100) step = 1;
        }
        unsigned char out2[32];
        pop_blake2s_final(&ctx, out2);
        if(memcmp(out, out2, 32) != 0) { printf("STREAM-MISMATCH at %zu\n", n); return 1; }
        free(buf);
    }
    return 0;
}
