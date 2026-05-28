#define _FILE_OFFSET_BITS 64
#define _POSIX_C_SOURCE 200809L
#include "io.h"

#include <errno.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

static void die(const char *msg) {
    fprintf(stderr, "error: %s: %s\n", msg, strerror(errno));
    exit(1);
}

Stream stream_open_read(const char *path) {
    Stream s = {0};
    s.fp     = fopen(path, "rb");
    if (!s.fp)
        die(path);
    s.little_endian = true;
    return s;
}

Stream stream_open_write(const char *path) {
    Stream s = {0};
    s.fp     = fopen(path, "wb");
    if (!s.fp)
        die(path);
    s.little_endian = false;
    return s;
}

Stream stream_from_mem(const uint8_t *buf, size_t len) {
    Stream s        = {0};
    s.mem           = buf;
    s.mem_len       = len;
    s.mem_pos       = 0;
    s.little_endian = false;
    return s;
}

void stream_close(Stream *s) {
    if (s->fp) {
        fclose(s->fp);
        s->fp = NULL;
    }
    s->mem = NULL;
}

void stream_seek(Stream *s, int64_t offset, int whence) {
    if (s->mem) {
        int64_t target;
        switch (whence) {
        case SEEK_SET:
            target = offset;
            break;
        case SEEK_CUR:
            target = (int64_t)s->mem_pos + offset;
            break;
        case SEEK_END:
            target = (int64_t)s->mem_len + offset;
            break;
        default:
            fprintf(stderr, "error: stream_seek: bad whence\n");
            exit(1);
        }
        if (target < 0 || (size_t)target > s->mem_len) {
            s->mem_pos = s->mem_len; /* mark as past-end; reads will return 0 bytes */
            return;
        }
        s->mem_pos = (size_t)target;
        return;
    }
    if (fseeko(s->fp, (off_t)offset, whence) != 0)
        die("fseeko");
}

int64_t stream_tell(Stream *s) {
    if (s->mem)
        return (int64_t)s->mem_pos;
    off_t pos = ftello(s->fp);
    if (pos == (off_t)-1)
        die("ftello");
    return (int64_t)pos;
}

size_t stream_read_bytes(Stream *s, void *dst, size_t len) {
    if (s->mem) {
        size_t avail = s->mem_len - s->mem_pos;
        size_t n     = len < avail ? len : avail;
        memcpy(dst, s->mem + s->mem_pos, n);
        s->mem_pos += n;
        return n;
    }
    return fread(dst, 1, len, s->fp);
}

uint8_t stream_read_u8(Stream *s) {
    if (s->mem) {
        if (s->mem_pos >= s->mem_len) {
            fprintf(stderr, "error: read_u8: eof\n");
            exit(1);
        }
        return s->mem[s->mem_pos++];
    }
    uint8_t v;
    if (fread(&v, 1, 1, s->fp) != 1)
        die("read_u8");
    return v;
}

static uint16_t bswap16(uint16_t v) {
    return (uint16_t)((v >> 8) | (v << 8));
}
static uint32_t bswap32(uint32_t v) {
    return ((v & 0xFF000000u) >> 24) | ((v & 0x00FF0000u) >> 8) | ((v & 0x0000FF00u) << 8) |
           ((v & 0x000000FFu) << 24);
}
static uint64_t bswap64(uint64_t v) {
    return ((uint64_t)bswap32((uint32_t)(v & 0xFFFFFFFFu)) << 32) |
           (uint64_t)bswap32((uint32_t)(v >> 32));
}

uint16_t stream_read_u16(Stream *s) {
    uint16_t v;
    stream_read_bytes(s, &v, 2);
    return s->little_endian ? v : bswap16(v);
}

uint32_t stream_read_u32(Stream *s) {
    uint32_t v;
    stream_read_bytes(s, &v, 4);
    return s->little_endian ? v : bswap32(v);
}

uint64_t stream_read_u64(Stream *s) {
    uint64_t v;
    stream_read_bytes(s, &v, 8);
    return s->little_endian ? v : bswap64(v);
}

int32_t stream_read_i32(Stream *s) {
    return (int32_t)stream_read_u32(s);
}
int64_t stream_read_i64(Stream *s) {
    return (int64_t)stream_read_u64(s);
}

float stream_read_f32(Stream *s) {
    uint32_t bits = stream_read_u32(s);
    float v;
    memcpy(&v, &bits, 4);
    return v;
}

char *stream_read_cstring(Stream *s, int64_t offset) {
    /* Validate against memory stream bounds before seeking. */
    if (s->mem && (offset < 0 || (size_t)offset >= s->mem_len))
        return NULL;

    int64_t saved = stream_tell(s);
    stream_seek(s, offset, SEEK_SET);

    size_t cap = 64, len = 0;
    char *buf = malloc(cap);
    if (!buf)
        die("malloc");

    for (;;) {
        uint8_t c;
        if (stream_read_bytes(s, &c, 1) != 1 || c == '\0')
            break;
        if (len + 1 >= cap) {
            cap *= 2;
            buf = realloc(buf, cap);
            if (!buf)
                die("realloc");
        }
        buf[len++] = (char)c;
    }
    buf[len] = '\0';

    stream_seek(s, saved, SEEK_SET);
    return buf;
}

uint8_t *stream_read_at(Stream *s, int64_t offset, size_t len) {
    int64_t saved = stream_tell(s);
    stream_seek(s, offset, SEEK_SET);

    uint8_t *buf = malloc(len);
    if (!buf)
        die("malloc");
    if (stream_read_bytes(s, buf, len) != len)
        die("stream_read_at");

    stream_seek(s, saved, SEEK_SET);
    return buf;
}

void stream_write_u8(Stream *s, uint8_t v) {
    fwrite(&v, 1, 1, s->fp);
}

void stream_write_u16(Stream *s, uint16_t v) {
    uint16_t w = s->little_endian ? v : bswap16(v);
    fwrite(&w, 2, 1, s->fp);
}

void stream_write_u32(Stream *s, uint32_t v) {
    uint32_t w = s->little_endian ? v : bswap32(v);
    fwrite(&w, 4, 1, s->fp);
}

void stream_write_u64(Stream *s, uint64_t v) {
    uint64_t w = s->little_endian ? v : bswap64(v);
    fwrite(&w, 8, 1, s->fp);
}

void stream_write_i32(Stream *s, int32_t v) {
    stream_write_u32(s, (uint32_t)v);
}

void stream_write_f32(Stream *s, float v) {
    uint32_t bits;
    memcpy(&bits, &v, 4);
    stream_write_u32(s, bits);
}

void stream_write_bytes(Stream *s, const void *src, size_t len) {
    fwrite(src, 1, len, s->fp);
}

void stream_write_zeros(Stream *s, size_t n) {
    static const uint8_t zero[512] = {0};
    while (n > 0) {
        size_t chunk = n < sizeof(zero) ? n : sizeof(zero);
        fwrite(zero, 1, chunk, s->fp);
        n -= chunk;
    }
}

void stream_align(Stream *s, size_t alignment) {
    int64_t pos = stream_tell(s);
    size_t rem  = (size_t)(pos % (int64_t)alignment);
    if (rem > 0)
        stream_write_zeros(s, alignment - rem);
}
