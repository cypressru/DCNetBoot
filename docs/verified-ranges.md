# Verified range fetching (CIN2)

CIN2 removes the asset arena's maximum-file ceiling. The signed catalogue still
names the whole content index by its ordinary truncated BLAKE2s ID, and every
file record retains its ordinary whole-blob ID. A mounted CIN2 index authorizes
a flat list of hashes for fixed 256 KiB chunks.

All integers are little-endian. The layout is:

```text
header:  <4s magic="CIN2", u16 version=2, u16 header_size=32,
          u32 chunk_size=262144, u32 file_count, u32 records_offset,
          u32 hashes_offset, u32 strings_offset, u32 total_size>
record:  <u32 path_offset, u16 path_length, u16 flags=0, u64 file_size,
          u8 whole_id[16], u32 first_chunk, u32 chunk_count>  (40 bytes)
hashes:  packed 16-byte chunk IDs
strings: packed, unterminated path bytes
```

For chunk `i`, hash exactly:

```text
BLAKE2s-256("POPL-CHUNK-v1\0" || whole_id || LE64(file_size) ||
            LE32(i) || LE32(chunk_length) || chunk_bytes)[0:16]
```

The console keeps three 256 KiB LRU slots, preferring to evict chunks no open
file is reading. A range response lands in an invalid
slot, is hashed completely, and becomes readable only after its hash matches the
verified index. Three failed fetch/verification attempts make the VFS read fail
with `EIO`; partial or corrupt network bytes are never copied to the caller.
Backward seeks hit either cached slot or refetch the destination chunk.

The whole-file ID remains the hash of the original bytes for compatibility and
deduplication. A conventional whole-file hash cannot prove an isolated range;
the signed, content-addressed index is the authenticated association between it
and the chunk list. `pop-content` generates both from the same input bytes.

Hash-table growth is 16 bytes per 256 KiB, or 64 bytes per MiB of content, plus
at most one partial chunk per nonempty file. The range cache is fixed at
768 KiB and does not grow with the largest file.

The session transport is used instead of HTTP Range. Its existing bulk request
already carries `(asset ID, offset, length)` and divides responses into small
frames so control traffic can interleave. The range client additionally checks
the returned object ID, total size, offset bounds, exact byte count, and local
chunk hash.

Chunk size, slot count and read-ahead are performance choices; they do not
change the authentication rule.
