/* Prints a chunk id for a fixed input; checked against the Python publisher. */
#include "../common/pop_pack.h"
#include <stdio.h>
#include <stdlib.h>

int main(void) {
    uint8_t data[1000];
    for(unsigned i = 0; i < sizeof data; i++) data[i] = (uint8_t)(i * 31 + 7);
    pop_asset_id_t whole = pop_asset_id_of(data, sizeof data);
    pop_asset_id_t chunk = pop_chunk_id_of(whole, sizeof data, 3, data + 100, 777);
    char hex[33]; pop_asset_id_format(chunk, hex);
    puts(hex);
    return 0;
}
