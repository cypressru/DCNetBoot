/* pop_vfs.h - mount a title's content index as a read-only KOS filesystem.
 *
 * Lets an engine written for a disc keep using fopen()/fs_open() while its
 * files stream from the server in verified 256 KiB chunks. The index is a CIN2
 * document (docs/verified-ranges.md), itself fetched by content id, so a
 * title's data is one hash in the catalogue's `content` field.
 *
 * Needs a live session transport (pop_transport_connect).
 */

#ifndef POP_VFS_H
#define POP_VFS_H

#include <stddef.h>
#include <stdint.h>

/* Register a VFS at `mountpoint` (e.g. "/pop") serving `index`. The caller
 * must already have checked the index against its content id; it is copied,
 * so the buffer may be freed afterwards. Returns the number of files, or -1. */
int pop_vfs_mount(const char *mountpoint, const void *index, size_t len);

void pop_vfs_unmount(void);

/* Files opened since mount. */
uint32_t pop_vfs_opens(void);

#endif /* POP_VFS_H */
