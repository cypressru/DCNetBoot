/* Host-side test for the pack reader.
 * Usage: test_pack <pack> <id> [id...]
 * Checks each id resolves and verifies, and that an absent id misses. */

#include "../common/pop_pack.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

static int failures;

static void ok(const char *what) {
    printf("  PASS  %s\n", what);
}

static void bad(const char *what, const char *detail) {
    printf("  FAIL  %s\n        %s\n", what, detail);
    failures++;
}

int main(int argc, char **argv) {
    if(argc < 3) {
        fprintf(stderr, "usage: %s <pack> <id> [id...]\n", argv[0]);
        return 2;
    }

    pop_pack_t pk;

    if(pop_pack_open(&pk, argv[1]) != 0) {
        fprintf(stderr, "cannot open pack %s\n", argv[1]);
        return 2;
    }

    printf("  pack opened: %u entries\n", pk.count);

    /* An unsorted index makes the binary search miss present entries. */
    int sorted = 1;

    for(uint32_t i = 1; i < pk.count; i++) {
        if(memcmp(pk.index[i - 1].prefix, pk.index[i].prefix, 8) > 0)
            sorted = 0;
    }

    sorted ? ok("index is sorted by prefix") : bad("index is sorted by prefix", "out of order");

    static uint8_t buf[1 << 20];
    int found = 0;

    for(int a = 2; a < argc; a++) {
        pop_asset_id_t id;

        if(pop_asset_id_parse(argv[a], &id) != 0) {
            bad("id parses", argv[a]);
            continue;
        }

        const pop_pack_entry_t *e = pop_pack_find(&pk, id);

        if(!e) {
            char d[128];
            snprintf(d, sizeof d, "%s not found in pack", argv[a]);
            bad("lookup hits", d);
            continue;
        }

        int n = pop_pack_read(&pk, e, id, buf, sizeof buf);

        if(n < 0) {
            char d[128];
            snprintf(d, sizeof d, "%s read/verify failed", argv[a]);
            bad("read verifies", d);
            continue;
        }

        found++;
    }

    char msg[96];
    snprintf(msg, sizeof msg, "all %d ids resolve and verify", found);
    if(found == argc - 2) ok(msg);

    /* Must miss, not return the nearest entry. */
    pop_asset_id_t bogus;
    memset(bogus.b, 0xAB, sizeof bogus.b);

    if(pop_pack_find(&pk, bogus) == NULL)
        ok("absent id reports a miss");
    else
        bad("absent id reports a miss", "returned an entry");

    /* Ids travel as hex in manifests and URLs. */
    pop_asset_id_t rt;
    char hex[33];

    pop_asset_id_parse(argv[2], &rt);
    pop_asset_id_format(rt, hex);

    if(strcmp(hex, argv[2]) == 0)
        ok("id hex round-trips");
    else
        bad("id hex round-trips", hex);

    pop_pack_close(&pk);
    return failures ? 1 : 0;
}
