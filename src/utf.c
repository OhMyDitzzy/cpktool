#include "utf.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

bool utf_read(Stream *s, UTF *dst) {
    int64_t base = stream_tell(s);

    char magic[4];
    stream_read_bytes(s, magic, 4);
    if (memcmp(magic, "@UTF", 4) != 0) {
        fprintf(stderr, "error: expected @UTF magic at 0x%llx\n", (unsigned long long)base);
        return false;
    }

    /*
     * @UTF header layout (big-endian, offsets from start of magic):
     *   0  "@UTF"          4 bytes
     *   4  table_size      u32
     *   8  rows_offset     u32  (relative to base+8)
     *  12  strings_offset  u32  (relative to base+8)
     *  16  data_offset     u32  (relative to base+8)
     *  20  table_name      u32  (offset into strings section)
     *  24  num_columns     u16
     *  26  row_length      u16
     *  28  num_rows        u32
     *  32  column definitions
     */
    int64_t ref = base + 8; /* all stored offsets are relative to this */

    dst->table_size     = (int32_t)stream_read_u32(s);
    dst->rows_offset    = (int32_t)stream_read_u32(s) + ref;
    dst->strings_offset = (int32_t)stream_read_u32(s) + ref;
    dst->data_offset    = (int32_t)stream_read_u32(s) + ref;
    dst->table_name     = (int32_t)stream_read_u32(s);
    dst->num_columns    = (int16_t)stream_read_u16(s);
    dst->row_length     = (int16_t)stream_read_u16(s);
    dst->num_rows       = (int32_t)stream_read_u32(s);
    /* stream is now at base+32, start of column definitions */

    dst->columns = calloc((size_t)dst->num_columns, sizeof(Column));
    if (!dst->columns)
        return false;

    for (int i = 0; i < dst->num_columns; i++) {
        uint8_t flags = stream_read_u8(s);
        if (flags == 0) {
            /* 3 padding bytes follow when the flag byte is 0. */
            stream_seek(s, 3, SEEK_CUR);
            flags = stream_read_u8(s);
        }
        dst->columns[i].flags = flags;

        int32_t name_off     = stream_read_i32(s);
        dst->columns[i].name = stream_read_cstring(s, dst->strings_offset + name_off);
    }

    dst->rows = calloc((size_t)dst->num_rows, sizeof(Row *));
    if (!dst->rows)
        return false;

    for (int j = 0; j < dst->num_rows; j++) {
        stream_seek(s, dst->rows_offset + (int64_t)(j * dst->row_length), SEEK_SET);

        dst->rows[j] = calloc((size_t)dst->num_columns, sizeof(Row));
        if (!dst->rows[j])
            return false;

        for (int i = 0; i < dst->num_columns; i++) {
            Row *cell  = &dst->rows[j][i];
            cell->type = -1;

            int storage = dst->columns[i].flags & (int)STORAGE_MASK;
            if (storage == STORAGE_NONE || storage == STORAGE_ZERO || storage == STORAGE_CONSTANT)
                continue;

            cell->type     = dst->columns[i].flags & (int)TYPE_MASK;
            cell->position = stream_tell(s);

            switch (cell->type) {
            case TYPE_1BYTE:
            case TYPE_1BYTE2:
                cell->u8 = stream_read_u8(s);
                break;

            case TYPE_2BYTE:
            case TYPE_2BYTE2:
                cell->u16 = stream_read_u16(s);
                break;

            case TYPE_4BYTE:
            case TYPE_4BYTE2:
                cell->u32 = stream_read_u32(s);
                break;

            case TYPE_8BYTE:
            case TYPE_8BYTE2:
                cell->u64 = stream_read_u64(s);
                break;

            case TYPE_FLOAT:
                cell->f32 = stream_read_f32(s);
                break;

            case TYPE_STRING: {
                int32_t soff = stream_read_i32(s);
                cell->str    = stream_read_cstring(s, dst->strings_offset + soff);
                break;
            }

            case TYPE_DATA: {
                int32_t doff   = stream_read_i32(s);
                int32_t dlen   = stream_read_i32(s);
                cell->position = dst->data_offset + doff;
                /* doff/dlen of 0xFFFFFFFF indicates an unset/garbage field. */
                if (dlen > 0 && dlen != (int32_t)0xFFFFFFFF && doff != (int32_t)0xFFFFFFFF) {
                    cell->data     = stream_read_at(s, cell->position, (size_t)dlen);
                    cell->data_len = (uint32_t)dlen;
                }
                break;
            }

            default:
                fprintf(stderr, "error: unhandled UTF type 0x%02x in column %d\n", cell->type, i);
                return false;
            }
        }
    }

    return true;
}

void utf_free(UTF *utf) {
    if (!utf)
        return;

    if (utf->columns) {
        for (int i = 0; i < utf->num_columns; i++)
            free(utf->columns[i].name);
        free(utf->columns);
    }

    if (utf->rows) {
        for (int j = 0; j < utf->num_rows; j++) {
            if (utf->rows[j]) {
                for (int i = 0; i < utf->num_columns; i++) {
                    free(utf->rows[j][i].str);
                    free(utf->rows[j][i].data);
                }
                free(utf->rows[j]);
            }
        }
        free(utf->rows);
    }
}

Row *utf_get_cell(const UTF *utf, int row, const char *col_name) {
    if (!utf || row < 0 || row >= utf->num_rows)
        return NULL;
    for (int i = 0; i < utf->num_columns; i++) {
        if (utf->columns[i].name && strcmp(utf->columns[i].name, col_name) == 0)
            return &utf->rows[row][i];
    }
    return NULL;
}

int64_t utf_get_position(const UTF *utf, int row, const char *col_name) {
    Row *cell = utf_get_cell(utf, row, col_name);
    return cell ? cell->position : -1;
}

FieldWidth utf_get_width(const UTF *utf, int row, const char *col_name) {
    Row *cell = utf_get_cell(utf, row, col_name);
    if (!cell || cell->type < 0)
        return 0;
    switch (cell->type) {
    case TYPE_1BYTE:
    case TYPE_1BYTE2:
        return FIELD_U8;
    case TYPE_2BYTE:
    case TYPE_2BYTE2:
        return FIELD_U16;
    case TYPE_4BYTE:
    case TYPE_4BYTE2:
        return FIELD_U32;
    case TYPE_8BYTE:
    case TYPE_8BYTE2:
        return FIELD_U64;
    case TYPE_FLOAT:
        return FIELD_F32;
    default:
        return 0;
    }
}

uint64_t utf_get_u64(const UTF *utf, int row, const char *col_name, uint64_t sentinel) {
    Row *cell = utf_get_cell(utf, row, col_name);
    if (!cell || cell->type < 0)
        return sentinel;
    switch (cell->type) {
    case TYPE_1BYTE:
    case TYPE_1BYTE2:
        return cell->u8;
    case TYPE_2BYTE:
    case TYPE_2BYTE2:
        return cell->u16;
    case TYPE_4BYTE:
    case TYPE_4BYTE2:
        return cell->u32;
    case TYPE_8BYTE:
    case TYPE_8BYTE2:
        return cell->u64;
    default:
        return sentinel;
    }
}

uint32_t utf_get_u32(const UTF *utf, int row, const char *col_name, uint32_t sentinel) {
    return (uint32_t)utf_get_u64(utf, row, col_name, (uint64_t)sentinel);
}

uint16_t utf_get_u16(const UTF *utf, int row, const char *col_name, uint16_t sentinel) {
    return (uint16_t)utf_get_u64(utf, row, col_name, (uint64_t)sentinel);
}

char *utf_get_str(const UTF *utf, int row, const char *col_name) {
    Row *cell = utf_get_cell(utf, row, col_name);
    if (!cell || cell->type != TYPE_STRING)
        return NULL;
    return cell->str;
}

uint8_t *utf_get_data(const UTF *utf, int row, const char *col_name, uint32_t *out_len) {
    Row *cell = utf_get_cell(utf, row, col_name);
    if (!cell || cell->type != TYPE_DATA) {
        *out_len = 0;
        return NULL;
    }
    *out_len = cell->data_len;
    return cell->data;
}
