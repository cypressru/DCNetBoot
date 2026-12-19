/* Host-side test for manifest_verify.
 * Usage: test_manifest <root.pub> <manifest>
 * Prints ACCEPT plus parsed fields, or REJECT plus the reason. */

#include "../loader/manifest.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

static size_t slurp(const char *path, char *buf, size_t cap) {
    FILE *f = fopen(path, "rb");
    if(!f) { fprintf(stderr, "cannot open %s\n", path); exit(2); }
    size_t n = fread(buf, 1, cap, f);
    fclose(f);
    return n;
}

int main(int argc, char **argv) {
    if(argc != 3) {
        fprintf(stderr, "usage: %s <root.pub> <manifest>\n", argv[0]);
        return 2;
    }

    char rootbuf[64];
    if(slurp(argv[1], rootbuf, sizeof rootbuf) != 32) {
        fprintf(stderr, "root key must be 32 raw bytes\n");
        return 2;
    }

    static char mbuf[8192];
    size_t mlen = slurp(argv[2], mbuf, sizeof mbuf);

    pop_manifest_t man;
    int rc = manifest_verify(mbuf, mlen, (const uint8_t *)rootbuf, &man);

    if(rc != 0) {
        printf("REJECT %s\n", manifest_error());
        return 1;
    }

    printf("ACCEPT size=%u min_loader=%u hash=",
           man.payload_size, man.min_loader_version);
    for(int i = 0; i < POP_BLAKE2S_LEN; i++)
        printf("%02x", man.payload_hash[i]);
    printf("\n");
    return 0;
}
