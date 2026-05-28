#ifndef CPKTOOL_IO_H
#define CPKTOOL_IO_H

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>
#include <stdio.h>

/* Endian-aware stream: wraps either a FILE* or an in-memory buffer.
   When mem != NULL the FILE* fields are unused. */
typedef struct {
    FILE *fp;
    const uint8_t *mem;
    size_t mem_len;
    size_t mem_pos;
    bool little_endian;
} Stream;

Stream stream_open_read(const char *path);
Stream stream_open_write(const char *path);

/* Create a read-only stream over an existing in-memory buffer.
   The caller retains ownership of buf and must ensure it outlives the stream. */
Stream stream_from_mem(const uint8_t *buf, size_t len);

void stream_close(Stream *s);

void stream_seek(Stream *s, int64_t offset, int whence);
int64_t stream_tell(Stream *s);

/* Primitive reads — endianness controlled by s->little_endian. */
uint8_t stream_read_u8(Stream *s);
uint16_t stream_read_u16(Stream *s);
uint32_t stream_read_u32(Stream *s);
uint64_t stream_read_u64(Stream *s);
int32_t stream_read_i32(Stream *s);
int64_t stream_read_i64(Stream *s);
float stream_read_f32(Stream *s);

/* Read exactly len bytes into dst. Returns number of bytes read. */
size_t stream_read_bytes(Stream *s, void *dst, size_t len);

/* Read a null-terminated C string from an arbitrary offset.
   Encoding is treated as opaque bytes; caller owns the returned pointer. */
char *stream_read_cstring(Stream *s, int64_t offset);

/* Read len bytes from offset without changing the stream position.
   Returns a heap-allocated buffer; caller must free. */
uint8_t *stream_read_at(Stream *s, int64_t offset, size_t len);

/* Primitive writes — endianness controlled by s->little_endian. */
void stream_write_u8(Stream *s, uint8_t v);
void stream_write_u16(Stream *s, uint16_t v);
void stream_write_u32(Stream *s, uint32_t v);
void stream_write_u64(Stream *s, uint64_t v);
void stream_write_i32(Stream *s, int32_t v);
void stream_write_f32(Stream *s, float v);
void stream_write_bytes(Stream *s, const void *src, size_t len);

/* Write n zero bytes. */
void stream_write_zeros(Stream *s, size_t n);

/* Pad the stream to the next multiple of alignment. */
void stream_align(Stream *s, size_t alignment);

#endif /* CPKTOOL_IO_H */
