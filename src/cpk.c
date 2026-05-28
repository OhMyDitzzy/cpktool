#define _FILE_OFFSET_BITS 64
#define _POSIX_C_SOURCE 200809L
#include "cpk.h"

#include "utf.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

/* Forward declarations for internal section parsers. */
static bool read_toc(CPK *cpk, Stream *s, uint64_t toc_offset, uint64_t content_offset);
static bool read_itoc(CPK *cpk, Stream *s, uint64_t itoc_offset, uint64_t content_offset,
                      uint16_t align);
static bool read_etoc(CPK *cpk, Stream *s, uint64_t etoc_offset);
static bool read_gtoc(CPK *cpk, Stream *s, uint64_t gtoc_offset);

static uint8_t *read_utf_packet(CPK *cpk, Stream *s, size_t *out_len);
static void push_entry(CPK *cpk, FileEntry entry);

CPK *cpk_new(void) {
    CPK *cpk = calloc(1, sizeof(CPK));
    if (!cpk)
        return NULL;
    cpk->file_table_cap = 64;
    cpk->file_table     = calloc(cpk->file_table_cap, sizeof(FileEntry));
    cpk->toc_offset     = OFFSET_INVALID;
    cpk->etoc_offset    = OFFSET_INVALID;
    cpk->itoc_offset    = OFFSET_INVALID;
    cpk->gtoc_offset    = OFFSET_INVALID;
    return cpk;
}

void cpk_free(CPK *cpk) {
    if (!cpk)
        return;
    for (size_t i = 0; i < cpk->file_table_len; i++) {
        free(cpk->file_table[i].dir_name);
        free(cpk->file_table[i].file_name);
        free(cpk->file_table[i].user_string);
        free(cpk->file_table[i].local_dir);
    }
    free(cpk->file_table);
    free(cpk->cpk_packet);
    free(cpk->toc_packet);
    free(cpk->itoc_packet);
    free(cpk->etoc_packet);
    free(cpk->gtoc_packet);
    free(cpk);
}

bool cpk_read(CPK *cpk, const char *path) {
    Stream s        = stream_open_read(path);
    s.little_endian = true;

    char magic[4];
    stream_read_bytes(&s, magic, 4);
    if (memcmp(magic, "CPK ", 4) != 0) {
        fprintf(stderr, "error: %s: not a CPK file\n", path);
        stream_close(&s);
        return false;
    }

    cpk->cpk_packet = read_utf_packet(cpk, &s, &cpk->cpk_packet_len);
    if (!cpk->cpk_packet) {
        stream_close(&s);
        return false;
    }

    /* Parse the CPK header UTF table. */
    Stream ms = stream_from_mem(cpk->cpk_packet, cpk->cpk_packet_len);
    UTF hdr   = {0};
    if (!utf_read(&ms, &hdr)) {
        stream_close(&s);
        return false;
    }

    FileEntry cpk_hdr = {
        .file_name       = strdup("CPK_HDR"),
        .file_offset     = 0,
        .file_offset_pos = stream_tell(&s) - (int64_t)cpk->cpk_packet_len - 0x10,
        .file_size       = (uint64_t)cpk->cpk_packet_len,
        .encrypted       = cpk->utf_encrypted,
        .file_type       = FTYPE_CPK,
        .toc_origin      = TOC_CPK,
    };
    push_entry(cpk, cpk_hdr);

    cpk->toc_offset     = utf_get_u64(&hdr, 0, "TocOffset", OFFSET_INVALID);
    cpk->etoc_offset    = utf_get_u64(&hdr, 0, "EtocOffset", OFFSET_INVALID);
    cpk->itoc_offset    = utf_get_u64(&hdr, 0, "ItocOffset", OFFSET_INVALID);
    cpk->gtoc_offset    = utf_get_u64(&hdr, 0, "GtocOffset", OFFSET_INVALID);
    cpk->content_offset = utf_get_u64(&hdr, 0, "ContentOffset", OFFSET_INVALID);

    uint32_t files = utf_get_u32(&hdr, 0, "Files", 0);
    uint16_t align = utf_get_u16(&hdr, 0, "Align", 1);
    (void)files;

    int64_t content_off_pos  = utf_get_position(&hdr, 0, "ContentOffset");
    FileEntry content_marker = {
        .file_name         = strdup("CONTENT_OFFSET"),
        .file_offset       = cpk->content_offset,
        .file_offset_pos   = content_off_pos,
        .file_offset_width = FIELD_U64,
        .file_type         = FTYPE_CONTENT,
        .toc_origin        = TOC_CPK,
    };
    push_entry(cpk, content_marker);

    if (cpk->toc_offset != OFFSET_INVALID) {
        int64_t pos = utf_get_position(&hdr, 0, "TocOffset");
        FileEntry e = {.file_name         = strdup("TOC_HDR"),
                       .file_offset       = cpk->toc_offset,
                       .file_offset_pos   = pos,
                       .file_offset_width = FIELD_U64,
                       .file_type         = FTYPE_HDR,
                       .toc_origin        = TOC_CPK};
        push_entry(cpk, e);
        if (!read_toc(cpk, &s, cpk->toc_offset, cpk->content_offset)) {
            utf_free(&hdr);
            stream_close(&s);
            return false;
        }
    }

    if (cpk->etoc_offset != OFFSET_INVALID) {
        int64_t pos = utf_get_position(&hdr, 0, "EtocOffset");
        FileEntry e = {.file_name         = strdup("ETOC_HDR"),
                       .file_offset       = cpk->etoc_offset,
                       .file_offset_pos   = pos,
                       .file_offset_width = FIELD_U64,
                       .file_type         = FTYPE_HDR,
                       .toc_origin        = TOC_CPK};
        push_entry(cpk, e);
        if (!read_etoc(cpk, &s, cpk->etoc_offset)) {
            utf_free(&hdr);
            stream_close(&s);
            return false;
        }
    }

    if (cpk->itoc_offset != OFFSET_INVALID) {
        int64_t pos = utf_get_position(&hdr, 0, "ItocOffset");
        FileEntry e = {.file_name         = strdup("ITOC_HDR"),
                       .file_offset       = cpk->itoc_offset,
                       .file_offset_pos   = pos,
                       .file_offset_width = FIELD_U64,
                       .file_type         = FTYPE_HDR,
                       .toc_origin        = TOC_CPK};
        push_entry(cpk, e);
        if (!read_itoc(cpk, &s, cpk->itoc_offset, cpk->content_offset, align)) {
            utf_free(&hdr);
            stream_close(&s);
            return false;
        }
    }

    if (cpk->gtoc_offset != OFFSET_INVALID) {
        int64_t pos = utf_get_position(&hdr, 0, "GtocOffset");
        FileEntry e = {.file_name         = strdup("GTOC_HDR"),
                       .file_offset       = cpk->gtoc_offset,
                       .file_offset_pos   = pos,
                       .file_offset_width = FIELD_U64,
                       .file_type         = FTYPE_HDR,
                       .toc_origin        = TOC_CPK};
        push_entry(cpk, e);
        read_gtoc(cpk, &s, cpk->gtoc_offset);
    }

    utf_free(&hdr);
    stream_close(&s);
    return true;
}

static bool read_toc(CPK *cpk, Stream *s, uint64_t toc_offset, uint64_t content_offset) {
    stream_seek(s, (int64_t)toc_offset, SEEK_SET);

    char magic[4];
    stream_read_bytes(s, magic, 4);
    if (memcmp(magic, "TOC ", 4) != 0) {
        fprintf(stderr, "error: expected TOC  magic at 0x%llx\n", (unsigned long long)toc_offset);
        return false;
    }

    cpk->toc_packet = read_utf_packet(cpk, s, &cpk->toc_packet_len);
    if (!cpk->toc_packet)
        return false;

    /* Mark the TOC_HDR entry as encrypted/size now that we have the packet. */
    for (size_t i = 0; i < cpk->file_table_len; i++) {
        if (cpk->file_table[i].file_name && strcmp(cpk->file_table[i].file_name, "TOC_HDR") == 0) {
            cpk->file_table[i].encrypted = cpk->utf_encrypted;
            cpk->file_table[i].file_size = (uint64_t)cpk->toc_packet_len;
            break;
        }
    }

    Stream ms = stream_from_mem(cpk->toc_packet, cpk->toc_packet_len);
    UTF toc   = {0};
    if (!utf_read(&ms, &toc)) {
        return false;
    }

    /* add_offset: the smaller of content_offset and toc_offset. */
    uint64_t add_offset = (content_offset < toc_offset) ? content_offset : toc_offset;

    for (int i = 0; i < toc.num_rows; i++) {
        FileEntry e  = {0};
        e.toc_origin = TOC_TOC;
        e.file_type  = FTYPE_FILE;

        char *dir   = utf_get_str(&toc, i, "DirName");
        char *name  = utf_get_str(&toc, i, "FileName");
        e.dir_name  = dir ? strdup(dir) : NULL;
        e.file_name = name ? strdup(name) : NULL;

        e.file_size       = utf_get_u64(&toc, i, "FileSize", 0);
        e.file_size_pos   = utf_get_position(&toc, i, "FileSize");
        e.file_size_width = utf_get_width(&toc, i, "FileSize");

        e.extract_size       = utf_get_u64(&toc, i, "ExtractSize", 0);
        e.extract_size_pos   = utf_get_position(&toc, i, "ExtractSize");
        e.extract_size_width = utf_get_width(&toc, i, "ExtractSize");

        uint64_t raw_off    = utf_get_u64(&toc, i, "FileOffset", 0);
        e.file_offset       = raw_off + add_offset;
        e.file_offset_pos   = utf_get_position(&toc, i, "FileOffset");
        e.file_offset_width = utf_get_width(&toc, i, "FileOffset");
        e.base_offset       = add_offset;

        e.id          = (int)utf_get_u32(&toc, i, "ID", 0);
        char *us      = utf_get_str(&toc, i, "UserString");
        e.user_string = us ? strdup(us) : NULL;

        push_entry(cpk, e);
    }

    utf_free(&toc);
    return true;
}

static bool read_etoc(CPK *cpk, Stream *s, uint64_t etoc_offset) {
    stream_seek(s, (int64_t)etoc_offset, SEEK_SET);

    char magic[4];
    stream_read_bytes(s, magic, 4);
    if (memcmp(magic, "ETOC", 4) != 0) {
        fprintf(stderr, "error: expected ETOC magic at 0x%llx\n", (unsigned long long)etoc_offset);
        return false;
    }

    cpk->etoc_packet = read_utf_packet(cpk, s, &cpk->etoc_packet_len);
    if (!cpk->etoc_packet)
        return false;

    for (size_t i = 0; i < cpk->file_table_len; i++) {
        if (cpk->file_table[i].file_name && strcmp(cpk->file_table[i].file_name, "ETOC_HDR") == 0) {
            cpk->file_table[i].encrypted = cpk->utf_encrypted;
            cpk->file_table[i].file_size = (uint64_t)cpk->etoc_packet_len;
            break;
        }
    }

    Stream ms = stream_from_mem(cpk->etoc_packet, cpk->etoc_packet_len);
    UTF etoc  = {0};
    if (!utf_read(&ms, &etoc)) {
        return false;
    }

    /* Annotate existing FILE entries with their LocalDir. */
    int fcount = 0;
    for (size_t i = 0; i < cpk->file_table_len; i++) {
        if (cpk->file_table[i].file_type != FTYPE_FILE)
            continue;
        char *ld                     = utf_get_str(&etoc, fcount, "LocalDir");
        cpk->file_table[i].local_dir = ld ? strdup(ld) : NULL;
        fcount++;
        if (fcount >= etoc.num_rows)
            break;
    }

    utf_free(&etoc);
    return true;
}

static bool read_itoc(CPK *cpk, Stream *s, uint64_t itoc_offset, uint64_t content_offset,
                      uint16_t align) {
    stream_seek(s, (int64_t)itoc_offset, SEEK_SET);

    char magic[4];
    stream_read_bytes(s, magic, 4);
    if (memcmp(magic, "ITOC", 4) != 0) {
        fprintf(stderr, "error: expected ITOC magic at 0x%llx\n", (unsigned long long)itoc_offset);
        return false;
    }

    cpk->itoc_packet = read_utf_packet(cpk, s, &cpk->itoc_packet_len);
    if (!cpk->itoc_packet)
        return false;

    for (size_t i = 0; i < cpk->file_table_len; i++) {
        if (cpk->file_table[i].file_name && strcmp(cpk->file_table[i].file_name, "ITOC_HDR") == 0) {
            cpk->file_table[i].encrypted = cpk->utf_encrypted;
            cpk->file_table[i].file_size = (uint64_t)cpk->itoc_packet_len;
            break;
        }
    }

    Stream ms = stream_from_mem(cpk->itoc_packet, cpk->itoc_packet_len);
    UTF itoc  = {0};
    if (!utf_read(&ms, &itoc)) {
        return false;
    }

    uint32_t dl_len = 0, dh_len = 0;
    uint8_t *data_l_raw = utf_get_data(&itoc, 0, "DataL", &dl_len);
    int64_t data_l_pos  = utf_get_position(&itoc, 0, "DataL");
    uint8_t *data_h_raw = utf_get_data(&itoc, 0, "DataH", &dh_len);
    int64_t data_h_pos  = utf_get_position(&itoc, 0, "DataH");

    /* id -> {size, extract_size, pos, width} for both DataL (u16) and DataH (u32). */
#define MAX_IDS 65536
    uint32_t sizes[MAX_IDS]  = {0};
    uint32_t csizes[MAX_IDS] = {0};
    int64_t size_pos[MAX_IDS];
    int64_t csize_pos[MAX_IDS];
    FieldWidth size_w[MAX_IDS]  = {0};
    FieldWidth csize_w[MAX_IDS] = {0};
    bool has_csize[MAX_IDS]     = {false};

    memset(size_pos, -1, sizeof(size_pos));
    memset(csize_pos, -1, sizeof(csize_pos));

    int ids[MAX_IDS];
    int id_count = 0;

    if (data_l_raw && dl_len > 0) {
        Stream lms = stream_from_mem(data_l_raw, dl_len);
        UTF dl     = {0};
        if (utf_read(&lms, &dl)) {
            for (int i = 0; i < dl.num_rows; i++) {
                uint16_t id  = utf_get_u16(&dl, i, "ID", 0);
                sizes[id]    = utf_get_u16(&dl, i, "FileSize", 0);
                size_pos[id] = utf_get_position(&dl, i, "FileSize") + data_l_pos;
                size_w[id]   = utf_get_width(&dl, i, "FileSize");

                Row *ext = utf_get_cell(&dl, i, "ExtractSize");
                if (ext && ext->type >= 0) {
                    csizes[id]    = ext->u16;
                    csize_pos[id] = utf_get_position(&dl, i, "ExtractSize") + data_l_pos;
                    csize_w[id]   = utf_get_width(&dl, i, "ExtractSize");
                    has_csize[id] = true;
                }
                ids[id_count++] = id;
            }
        }
        utf_free(&dl);
    }

    if (data_h_raw && dh_len > 0) {
        Stream hms = stream_from_mem(data_h_raw, dh_len);
        UTF dh     = {0};
        if (utf_read(&hms, &dh)) {
            for (int i = 0; i < dh.num_rows; i++) {
                uint16_t id  = utf_get_u16(&dh, i, "ID", 0);
                sizes[id]    = utf_get_u32(&dh, i, "FileSize", 0);
                size_pos[id] = utf_get_position(&dh, i, "FileSize") + data_h_pos;
                size_w[id]   = utf_get_width(&dh, i, "FileSize");

                Row *ext = utf_get_cell(&dh, i, "ExtractSize");
                if (ext && ext->type >= 0) {
                    csizes[id]    = ext->u32;
                    csize_pos[id] = utf_get_position(&dh, i, "ExtractSize") + data_h_pos;
                    csize_w[id]   = utf_get_width(&dh, i, "ExtractSize");
                    has_csize[id] = true;
                }
                ids[id_count++] = id;
            }
        }
        utf_free(&dh);
    }

    /* Sort IDs ascending — ITOC can store them out of order. */
    for (int a = 0; a < id_count - 1; a++)
        for (int b = a + 1; b < id_count; b++)
            if (ids[a] > ids[b]) {
                int t  = ids[a];
                ids[a] = ids[b];
                ids[b] = t;
            }

    uint64_t base = content_offset;
    for (int i = 0; i < id_count; i++) {
        int id       = ids[i];
        FileEntry e  = {0};
        e.toc_origin = TOC_ITOC;
        e.file_type  = FTYPE_FILE;

        char name_buf[8];
        snprintf(name_buf, sizeof(name_buf), "%04d", id);
        e.file_name = strdup(name_buf);

        e.file_size       = sizes[id];
        e.file_size_pos   = size_pos[id];
        e.file_size_width = size_w[id];

        if (has_csize[id]) {
            e.extract_size       = csizes[id];
            e.extract_size_pos   = csize_pos[id];
            e.extract_size_width = csize_w[id];
        }

        e.file_offset = base;
        e.id          = id;

        push_entry(cpk, e);

        uint64_t sz = sizes[id];
        if (align > 0 && (sz % align) > 0)
            base += sz + (align - (sz % align));
        else
            base += sz;
    }

    utf_free(&itoc);
    return true;
}

static bool read_gtoc(CPK *cpk __attribute__((unused)), Stream *s, uint64_t gtoc_offset) {
    stream_seek(s, (int64_t)gtoc_offset, SEEK_SET);

    char magic[4];
    stream_read_bytes(s, magic, 4);
    if (memcmp(magic, "GTOC", 4) != 0) {
        fprintf(stderr, "error: expected GTOC magic at 0x%llx\n", (unsigned long long)gtoc_offset);
        return false;
    }
    /* GTOC has no extractable file entries; skip its header. */
    stream_seek(s, 0xC, SEEK_CUR);
    return true;
}

/* Read the 4-byte unk + 8-byte size framing, then the payload.
   The outer size field is unreliable on some CPK variants — it can omit the
   strings and data sections. After decryption we read table_size from the
   @UTF header itself (bytes 4-7, big-endian); the authoritative buffer length
   is table_size+8. Extra bytes are read and decrypted if needed. */
static uint8_t *read_utf_packet(CPK *cpk, Stream *s, size_t *out_len) {
    s->little_endian = true;
    /* int32 unknown */ stream_read_u32(s);
    int64_t outer_size = (int64_t)stream_read_u64(s);
    s->little_endian   = false;

    if (outer_size <= 0 || outer_size > 0x10000000) {
        fprintf(stderr, "error: implausible UTF packet size %lld\n", (long long)outer_size);
        return NULL;
    }

    uint8_t *buf = malloc((size_t)outer_size);
    if (!buf)
        return NULL;
    if (stream_read_bytes(s, buf, (size_t)outer_size) != (size_t)outer_size) {
        free(buf);
        return NULL;
    }

    cpk->utf_encrypted = false;
    if (!(buf[0] == 0x40 && buf[1] == 0x55 && buf[2] == 0x54 && buf[3] == 0x46)) {
        cpk_crypt_utf(buf, buf, (size_t)outer_size);
        cpk->utf_encrypted = true;
    }

    /* table_size at bytes 4-7 (big-endian) covers everything after the 8-byte
       preamble, so the true total buffer length is table_size + 8. */
    uint32_t table_size = ((uint32_t)buf[4] << 24) | ((uint32_t)buf[5] << 16) |
                          ((uint32_t)buf[6] << 8) | (uint32_t)buf[7];
    size_t true_size = (size_t)table_size + 8;

    if (true_size > (size_t)outer_size) {
        size_t extra = true_size - (size_t)outer_size;
        buf          = realloc(buf, true_size);
        if (!buf)
            return NULL;
        if (stream_read_bytes(s, buf + outer_size, extra) != extra) {
            free(buf);
            return NULL;
        }
        /* Decrypt the tail using the keystream continued from outer_size. */
        if (cpk->utf_encrypted)
            cpk_crypt_utf_at(buf + outer_size, buf + outer_size, extra, (size_t)outer_size);
    }

    *out_len = true_size;
    return buf;
}

static void push_entry(CPK *cpk, FileEntry entry) {
    if (cpk->file_table_len == cpk->file_table_cap) {
        cpk->file_table_cap *= 2;
        cpk->file_table = realloc(cpk->file_table, cpk->file_table_cap * sizeof(FileEntry));
    }
    cpk->file_table[cpk->file_table_len++] = entry;
}

void cpk_crypt_utf(const uint8_t *in, uint8_t *out, size_t len) {
    uint32_t m       = 0x0000655f;
    const uint32_t t = 0x00004115;
    for (size_t i = 0; i < len; i++) {
        out[i] = in[i] ^ (uint8_t)(m & 0xff);
        m *= t;
    }
}

/* Same XOR cipher but fast-forwarded to keystream position `offset`.
   Used when decrypting a tail that was read after the initial chunk. */
void cpk_crypt_utf_at(const uint8_t *in, uint8_t *out, size_t len, size_t offset) {
    uint32_t m       = 0x0000655f;
    const uint32_t t = 0x00004115;
    for (size_t i = 0; i < offset; i++)
        m *= t;
    for (size_t i = 0; i < len; i++) {
        out[i] = in[i] ^ (uint8_t)(m & 0xff);
        m *= t;
    }
}

void cpk_patch_packet(uint8_t *packet, int64_t pos, uint64_t value, FieldWidth w) {
    if (pos < 0)
        return;
    uint8_t *p = packet + pos;
    /* Packets are big-endian. */
    switch (w) {
    case FIELD_U8:
        p[0] = (uint8_t)value;
        break;
    case FIELD_U16:
        p[0] = (uint8_t)(value >> 8);
        p[1] = (uint8_t)(value);
        break;
    case FIELD_U32:
        p[0] = (uint8_t)(value >> 24);
        p[1] = (uint8_t)(value >> 16);
        p[2] = (uint8_t)(value >> 8);
        p[3] = (uint8_t)(value);
        break;
    case FIELD_U64:
        p[0] = (uint8_t)(value >> 56);
        p[1] = (uint8_t)(value >> 48);
        p[2] = (uint8_t)(value >> 40);
        p[3] = (uint8_t)(value >> 32);
        p[4] = (uint8_t)(value >> 24);
        p[5] = (uint8_t)(value >> 16);
        p[6] = (uint8_t)(value >> 8);
        p[7] = (uint8_t)(value);
        break;
    default:
        break;
    }
}

void cpk_update_entry(CPK *cpk, FileEntry *e) {
    if (e->file_type != FTYPE_FILE && e->file_type != FTYPE_HDR)
        return;

    uint8_t **pkt = NULL;
    switch (e->toc_origin) {
    case TOC_CPK:
        pkt = &cpk->cpk_packet;
        break;
    case TOC_TOC:
        pkt = &cpk->toc_packet;
        break;
    case TOC_ITOC:
        pkt = &cpk->itoc_packet;
        break;
    case TOC_ETOC:
        pkt = &cpk->etoc_packet;
        break;
    default:
        fprintf(stderr, "error: cpk_update_entry: unhandled TOC origin %d\n", e->toc_origin);
        return;
    }

    if (e->extract_size_pos > 0)
        cpk_patch_packet(*pkt, e->extract_size_pos, e->extract_size, e->extract_size_width);

    if (e->file_size_pos > 0)
        cpk_patch_packet(*pkt, e->file_size_pos, e->file_size, e->file_size_width);

    if (e->file_offset_pos > 0) {
        /* TOC file offsets are stored relative to the start of the TOC section
           (0x800-aligned), not as absolute file positions. */
        uint64_t stored = e->file_offset;
        if (e->toc_origin == TOC_TOC)
            stored -= 0x800;
        cpk_patch_packet(*pkt, e->file_offset_pos, stored, e->file_offset_width);
    }
}

static void write_packet(Stream *out, const char *id, uint64_t position, const uint8_t *packet,
                         size_t packet_len, bool was_encrypted) {
    if (position == OFFSET_INVALID)
        return;

    stream_seek(out, (int64_t)position, SEEK_SET);

    /* Re-encrypt if the original packet was encrypted. */
    uint8_t *enc = malloc(packet_len);
    if (was_encrypted)
        cpk_crypt_utf(packet, enc, packet_len);
    else
        memcpy(enc, packet, packet_len);

    stream_write_bytes(out, id, 4);
    out->little_endian = true;
    stream_write_i32(out, 0);
    stream_write_u64(out, (uint64_t)packet_len);
    out->little_endian = false;
    stream_write_bytes(out, enc, packet_len);

    free(enc);
}

void cpk_write_cpk(CPK *cpk, Stream *out) {
    write_packet(out, "CPK ", 0, cpk->cpk_packet, cpk->cpk_packet_len, cpk->utf_encrypted);
    /* The CRI copyright string lives at offset 0x7FA from the start of the file. */
    stream_seek(out, 0x800 - 6, SEEK_SET);
    stream_write_bytes(out, "(c)CRI", 6);
}

void cpk_write_toc(CPK *cpk, Stream *out) {
    write_packet(out, "TOC ", cpk->toc_offset, cpk->toc_packet, cpk->toc_packet_len,
                 cpk->utf_encrypted);
}

void cpk_write_itoc(CPK *cpk, Stream *out) {
    write_packet(out, "ITOC", cpk->itoc_offset, cpk->itoc_packet, cpk->itoc_packet_len,
                 cpk->utf_encrypted);
}

void cpk_write_etoc(CPK *cpk, Stream *out) {
    write_packet(out, "ETOC", cpk->etoc_offset, cpk->etoc_packet, cpk->etoc_packet_len,
                 cpk->utf_encrypted);
}

void cpk_write_gtoc(CPK *cpk, Stream *out) {
    write_packet(out, "GTOC", cpk->gtoc_offset, cpk->gtoc_packet, cpk->gtoc_packet_len,
                 cpk->utf_encrypted);
}

static uint16_t next_bits_fn(const uint8_t *input, int *off, uint8_t *pool, int *left, int count);

uint8_t *cpk_decompress(const uint8_t *input, size_t input_len, size_t uncompressed_size,
                        size_t *out_len) {
    if (input_len < 0x10 + 0x100)
        return NULL;

    /* Bytes 8-11: uncompressed body size; 12-15: offset of the 0x100-byte header
       within the input buffer (relative to byte 0x10). */
    uint32_t body_size =
        (uint32_t)(input[8] | (input[9] << 8) | (input[10] << 16) | (input[11] << 24));
    uint32_t hdr_offset =
        (uint32_t)(input[12] | (input[13] << 8) | (input[14] << 16) | (input[15] << 24));
    (void)uncompressed_size;

    size_t result_size = (size_t)body_size + 0x100;
    uint8_t *result    = malloc(result_size);
    if (!result)
        return NULL;

    /* The uncompressed 0x100-byte header is stored verbatim at the end of the
       input buffer; copy it to the beginning of the output. */
    memcpy(result, input + hdr_offset + 0x10, 0x100);

    int input_end  = (int)input_len - 0x100 - 1;
    int input_off  = input_end;
    int output_end = (int)(0x100 + body_size) - 1;

    uint8_t bit_pool = 0;
    int bits_left    = 0;
    int bytes_out    = 0;

    const int vle_lens[4] = {2, 3, 5, 8};

    /* Bit reader that consumes from the back of the compressed stream. */
#define NEXT_BITS(n) next_bits_fn(input, &input_off, &bit_pool, &bits_left, (n))

    while (bytes_out < (int)body_size) {
        if (NEXT_BITS(1)) {
            int back_off = output_end - bytes_out + (int)NEXT_BITS(13) + 3;
            int back_len = 3;
            int level;
            for (level = 0; level < 4; level++) {
                int chunk = (int)NEXT_BITS(vle_lens[level]);
                back_len += chunk;
                if (chunk != ((1 << vle_lens[level]) - 1))
                    break;
            }
            if (level == 4) {
                int chunk;
                do {
                    chunk = (int)NEXT_BITS(8);
                    back_len += chunk;
                } while (chunk == 255);
            }
            for (int i = 0; i < back_len; i++) {
                result[output_end - bytes_out] = result[back_off--];
                bytes_out++;
            }
        } else {
            result[output_end - bytes_out] = (uint8_t)NEXT_BITS(8);
            bytes_out++;
        }
    }
#undef NEXT_BITS

    *out_len = result_size;
    return result;
}

/* Pull bit_count bits from the compressed bitstream (reads backward). */
static uint16_t next_bits_fn(const uint8_t *input, int *off, uint8_t *pool, int *left, int count) {
    uint16_t out = 0;
    int produced = 0;
    while (produced < count) {
        if (*left == 0) {
            *pool = input[(*off)--];
            *left = 8;
        }
        int take = (*left > count - produced) ? count - produced : *left;
        out =
            (uint16_t)((out << take) | ((uint16_t)((*pool >> (*left - take)) & ((1 << take) - 1))));
        *left -= take;
        produced += take;
    }
    return out;
}
