/* pop_catalogue.h - the list of titles the service offers.
 *
 * Line-oriented, parsed with no heap. Unknown lines are skipped so newer
 * servers can add fields without breaking older launchers.
 *
 *     title gallery
 *     name Gallery
 *     cover 4bb18c91626a883e1942097710fac692 67584
 *     payload 9a11760f2f962694ada4f793989f1ea0 349220
 *
 *     title example
 *     name Example Lua Title
 *     cover ac8b9c15a73b2bdbec808ab276a246a2 67584
 *     engine luaengine
 *     content b651449039806273d624437c520973c0 12000
 *
 * A standalone title has its own `payload`. An engine-hosted title names an
 * `engine` (another title's payload) plus `content` for it, so titles share
 * one engine download.
 */

#ifndef POP_CATALOGUE_H
#define POP_CATALOGUE_H

#include "pop_asset.h"

#define POP_TITLE_MAX       32
#define POP_TITLE_NAME_MAX  40
#define POP_TITLE_SLUG_MAX  24
#define POP_ENGINE_MAX      24

typedef struct {
    char           slug[POP_TITLE_SLUG_MAX];
    char           name[POP_TITLE_NAME_MAX];
    char           engine[POP_ENGINE_MAX];   /* empty when standalone */

    pop_asset_id_t cover;
    uint32_t       cover_bytes;

    /* The binary to run. For an engine-hosted title, the engine's payload,
     * filled in by pop_catalogue_parse(). */
    pop_asset_id_t payload;
    uint32_t       payload_bytes;

    /* Content the engine should load. Zero for standalone titles. */
    pop_asset_id_t content;
    uint32_t       content_bytes;

    bool           has_cover;
    bool           has_payload;
} pop_title_t;

typedef struct {
    pop_title_t titles[POP_TITLE_MAX];
    uint32_t    count;
} pop_catalogue_t;

/* Parse a catalogue document. Returns titles found, or -1.
 * `text` need not be NUL-terminated; malformed entries are skipped. */
int pop_catalogue_parse(const char *text, size_t len, pop_catalogue_t *out);

int pop_catalogue_fetch(uint32_t server_ip, uint16_t port, const char *path,
                        pop_catalogue_t *out);

/* Find a title by slug, or NULL. */
const pop_title_t *pop_catalogue_find(const pop_catalogue_t *c, const char *slug);

#endif /* POP_CATALOGUE_H */
