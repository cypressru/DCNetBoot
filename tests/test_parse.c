/* Boundary cases for the bounded field parsers in pop_signed.c. */

#include "../common/pop_signed.h"

#include <stdio.h>
#include <string.h>

static int failures;

static void u32(const char *s, int want_rc, uint32_t want) {
    uint32_t v = 0xDEADBEEF;
    int rc = pop_parse_u32(s, strlen(s), &v);

    if(rc != want_rc || (rc == 0 && v != want)) {
        printf("FAIL u32 \"%s\": rc=%d v=%lu\n", s, rc, (unsigned long)v);
        failures++;
    }
}

static void hex(const char *s, size_t bytes, int want_rc) {
    uint8_t out[32];
    int rc = pop_parse_hex(s, strlen(s), out, bytes);

    if(rc != want_rc) {
        printf("FAIL hex \"%s\" (%zu bytes): rc=%d\n", s, bytes, rc);
        failures++;
    }
}

int main(void) {
    u32("0", 0, 0);
    u32("4294967295", 0, 4294967295u);
    u32("4294967296", -1, 0);
    u32("99999999999", -1, 0);
    u32("", -1, 0);
    u32("12abc", -1, 0);
    u32(" 12", -1, 0);
    u32("-1", -1, 0);

    hex("00ff", 2, 0);
    hex("00FF", 2, 0);
    hex("00f", 2, -1);
    hex("00fff", 2, -1);
    hex("0g00", 2, -1);

    if(failures == 0)
        puts("ok");

    return failures ? 1 : 0;
}
