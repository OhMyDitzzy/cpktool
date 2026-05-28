#ifndef CPKTOOL_CPK_H
#define CPKTOOL_CPK_H

#include "io.h"
#include "types.h"

#include <stdbool.h>

/* Allocate and zero-initialise a CPK state. */
CPK *cpk_new(void);

/* Release all resources owned by cpk, then free the pointer. */
void cpk_free(CPK *cpk);

/* Parse a CPK archive from path and populate cpk.
   Returns true on success. */
bool cpk_read(CPK *cpk, const char *path);

/* Write the four header packets back at their recorded offsets.
   out must be open for writing and positioned correctly by the caller. */
void cpk_write_cpk(CPK *cpk, Stream *out);
void cpk_write_toc(CPK *cpk, Stream *out);
void cpk_write_itoc(CPK *cpk, Stream *out);
void cpk_write_etoc(CPK *cpk, Stream *out);
void cpk_write_gtoc(CPK *cpk, Stream *out);

/* Patch an in-memory packet at pos with value of width w (big-endian). */
void cpk_patch_packet(uint8_t *packet, int64_t pos, uint64_t value, FieldWidth w);

/* Sync a FileEntry's size and offset fields back into the relevant packet. */
void cpk_update_entry(CPK *cpk, FileEntry *entry);

/* XOR-based UTF encryption/decryption (same key for both directions). */
void cpk_crypt_utf(const uint8_t *in, uint8_t *out, size_t len);

/* Same cipher but the keystream is advanced to byte `offset` before starting.
   Used to decrypt a partial tail read separately from the initial chunk. */
void cpk_crypt_utf_at(const uint8_t *in, uint8_t *out, size_t len, size_t offset);

/* CRILAYLA decompression. Returns heap-allocated output; caller must free.
   uncompressed_size should match the ExtractSize field from the TOC. */
uint8_t *cpk_decompress(const uint8_t *input, size_t input_len, size_t uncompressed_size,
                        size_t *out_len);

#endif /* CPKTOOL_CPK_H */
