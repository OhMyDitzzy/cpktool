#define _FILE_OFFSET_BITS 64
#define _POSIX_C_SOURCE 200809L
#include "utf_write.h"

#include "types.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

/* Internal per-cell value union. */
typedef struct {
    uint64_t u64;
    char *str;     /* heap-allocated, NULL if unused */
    uint8_t *data; /* heap-allocated, NULL if unused */
    uint32_t data_len;
} WCell;

typedef struct {
    char name[128];
    uint8_t flags; /* STORAGE_* | TYPE_* */
    /* constant value storage */
    uint64_t const_u64;
    char *const_str; /* heap-allocated */
} WColumn;

struct UtfWriter {
    char *table_name;

    WColumn *cols;
    int num_cols;
    int col_cap;

    WCell *cells; /* [num_rows * col_cap], row-major */
    int num_rows;
    int row_cap;
};

static int find_col(const UtfWriter *w, const char *name) {
    for (int i = 0; i < w->num_cols; i++)
        if (strcmp(w->cols[i].name, name) == 0)
            return i;
    return -1;
}

UtfWriter *utfw_new(const char *table_name) {
    UtfWriter *w = calloc(1, sizeof(*w));
    if (!w)
        return NULL;
    w->table_name = strdup(table_name);
    w->col_cap    = 16;
    w->cols       = calloc((size_t)w->col_cap, sizeof(WColumn));
    w->row_cap    = 16;
    w->cells      = calloc((size_t)(w->row_cap * w->col_cap), sizeof(WCell));
    return w;
}

void utfw_free(UtfWriter *w) {
    if (!w)
        return;
    free(w->table_name);
    for (int i = 0; i < w->num_cols; i++)
        free(w->cols[i].const_str);
    free(w->cols);
    if (w->cells) {
        for (int r = 0; r < w->num_rows; r++)
            for (int c = 0; c < w->num_cols; c++) {
                free(w->cells[r * w->col_cap + c].str);
                free(w->cells[r * w->col_cap + c].data);
            }
        free(w->cells);
    }
    free(w);
}

static void add_col(UtfWriter *w, const char *name, uint8_t flags) {
    if (w->num_cols == w->col_cap) {
        int new_cap = w->col_cap * 2;
        w->cols     = realloc(w->cols, (size_t)new_cap * sizeof(WColumn));
        /* Expand cells array too (insert new column slots for existing rows). */
        WCell *new_cells = calloc((size_t)(w->row_cap * new_cap), sizeof(WCell));
        for (int r = 0; r < w->num_rows; r++)
            memcpy(new_cells + r * new_cap, w->cells + r * w->col_cap,
                   (size_t)w->num_cols * sizeof(WCell));
        free(w->cells);
        w->cells   = new_cells;
        w->col_cap = new_cap;
    }
    WColumn *col = &w->cols[w->num_cols++];
    memset(col, 0, sizeof(*col));
    snprintf(col->name, sizeof(col->name), "%s", name);
    col->flags = flags;
}

void utfw_add_col_perrow(UtfWriter *w, const char *name, int type) {
    add_col(w, name, (uint8_t)(STORAGE_PERROW | type));
}
void utfw_add_col_zero(UtfWriter *w, const char *name, int type) {
    add_col(w, name, (uint8_t)(STORAGE_ZERO | type));
}

void utfw_add_col_const_u8(UtfWriter *w, const char *name, uint8_t v) {
    add_col(w, name, (uint8_t)(STORAGE_CONSTANT | TYPE_1BYTE));
    w->cols[w->num_cols - 1].const_u64 = v;
}
void utfw_add_col_const_u16(UtfWriter *w, const char *name, uint16_t v) {
    add_col(w, name, (uint8_t)(STORAGE_CONSTANT | TYPE_2BYTE));
    w->cols[w->num_cols - 1].const_u64 = v;
}
void utfw_add_col_const_u32(UtfWriter *w, const char *name, uint32_t v) {
    add_col(w, name, (uint8_t)(STORAGE_CONSTANT | TYPE_4BYTE));
    w->cols[w->num_cols - 1].const_u64 = v;
}
void utfw_add_col_const_u64(UtfWriter *w, const char *name, uint64_t v) {
    add_col(w, name, (uint8_t)(STORAGE_CONSTANT | TYPE_8BYTE));
    w->cols[w->num_cols - 1].const_u64 = v;
}
void utfw_add_col_const_str(UtfWriter *w, const char *name, const char *s) {
    add_col(w, name, (uint8_t)(STORAGE_CONSTANT | TYPE_STRING));
    w->cols[w->num_cols - 1].const_str = strdup(s ? s : "");
}

int utfw_add_row(UtfWriter *w) {
    if (w->num_rows == w->row_cap) {
        int new_cap = w->row_cap * 2;
        w->cells    = realloc(w->cells, (size_t)(new_cap * w->col_cap) * sizeof(WCell));
        memset(w->cells + w->row_cap * w->col_cap, 0,
               (size_t)((new_cap - w->row_cap) * w->col_cap) * sizeof(WCell));
        w->row_cap = new_cap;
    }
    return w->num_rows++;
}

void utfw_set_u8(UtfWriter *w, int row, const char *col, uint8_t v) {
    int ci = find_col(w, col);
    if (ci < 0)
        return;
    w->cells[row * w->col_cap + ci].u64 = v;
}
void utfw_set_u16(UtfWriter *w, int row, const char *col, uint16_t v) {
    int ci = find_col(w, col);
    if (ci < 0)
        return;
    w->cells[row * w->col_cap + ci].u64 = v;
}
void utfw_set_u32(UtfWriter *w, int row, const char *col, uint32_t v) {
    int ci = find_col(w, col);
    if (ci < 0)
        return;
    w->cells[row * w->col_cap + ci].u64 = v;
}
void utfw_set_u64(UtfWriter *w, int row, const char *col, uint64_t v) {
    int ci = find_col(w, col);
    if (ci < 0)
        return;
    w->cells[row * w->col_cap + ci].u64 = v;
}
void utfw_set_str(UtfWriter *w, int row, const char *col, const char *s) {
    int ci = find_col(w, col);
    if (ci < 0)
        return;
    WCell *cell = &w->cells[row * w->col_cap + ci];
    free(cell->str);
    cell->str = strdup(s ? s : "");
}
void utfw_set_data(UtfWriter *w, int row, const char *col, uint8_t *data, uint32_t len) {
    int ci = find_col(w, col);
    if (ci < 0)
        return;
    WCell *cell = &w->cells[row * w->col_cap + ci];
    free(cell->data);
    cell->data     = data;
    cell->data_len = len;
}

/* String pool: intern a string and return its offset in the section. */
typedef struct {
    char **strs;
    uint32_t *offs;
    int count, cap;
    uint32_t total; /* current byte size of the strings section */
} StringPool;

static uint32_t pool_intern(StringPool *p, const char *s) {
    if (!s)
        s = "";
    for (int i = 0; i < p->count; i++)
        if (strcmp(p->strs[i], s) == 0)
            return p->offs[i];
    if (p->count == p->cap) {
        p->cap  = p->cap ? p->cap * 2 : 16;
        p->strs = realloc(p->strs, (size_t)p->cap * sizeof(char *));
        p->offs = realloc(p->offs, (size_t)p->cap * sizeof(uint32_t));
    }
    p->strs[p->count] = strdup(s);
    p->offs[p->count] = p->total;
    p->total += (uint32_t)(strlen(s) + 1);
    return p->offs[p->count++];
}

static void pool_free(StringPool *p) {
    for (int i = 0; i < p->count; i++)
        free(p->strs[i]);
    free(p->strs);
    free(p->offs);
}

static void write_be_u16(uint8_t *p, uint16_t v) {
    p[0] = v >> 8;
    p[1] = v;
}
static void write_be_u32(uint8_t *p, uint32_t v) {
    p[0] = v >> 24;
    p[1] = v >> 16;
    p[2] = v >> 8;
    p[3] = v;
}
static void write_be_u64(uint8_t *p, uint64_t v) {
    write_be_u32(p, (uint32_t)(v >> 32));
    write_be_u32(p + 4, (uint32_t)(v));
}

static int type_size(int t) {
    switch (t & TYPE_MASK) {
    case TYPE_1BYTE:
    case TYPE_1BYTE2:
        return 1;
    case TYPE_2BYTE:
    case TYPE_2BYTE2:
        return 2;
    case TYPE_4BYTE:
    case TYPE_4BYTE2:
        return 4;
    case TYPE_8BYTE:
    case TYPE_8BYTE2:
        return 8;
    case TYPE_FLOAT:
        return 4;
    case TYPE_STRING:
        return 4;
    case TYPE_DATA:
        return 8;
    default:
        return 0;
    }
}

uint8_t *utfw_serialize(const UtfWriter *w, size_t *out_len) {
    StringPool sp = {0};

    /* Intern the table name first so it lands at offset 0. */
    pool_intern(&sp, w->table_name);

    /* Intern all column names and constant strings. */
    for (int c = 0; c < w->num_cols; c++) {
        pool_intern(&sp, w->cols[c].name);
        if ((w->cols[c].flags & STORAGE_MASK) == STORAGE_CONSTANT &&
            (w->cols[c].flags & TYPE_MASK) == TYPE_STRING)
            pool_intern(&sp, w->cols[c].const_str ? w->cols[c].const_str : "");
    }

    /* Intern all PERROW string cell values. */
    for (int r = 0; r < w->num_rows; r++)
        for (int c = 0; c < w->num_cols; c++) {
            if ((w->cols[c].flags & STORAGE_MASK) != STORAGE_PERROW)
                continue;
            if ((w->cols[c].flags & TYPE_MASK) != TYPE_STRING)
                continue;
            const WCell *cell = &w->cells[r * w->col_cap + c];
            pool_intern(&sp, cell->str ? cell->str : "");
        }

    /* Calculate the size of the column definitions section. */
    uint32_t col_defs_size = 0;
    for (int c = 0; c < w->num_cols; c++) {
        col_defs_size += 5; /* 1 flag byte + 4 name_offset bytes */
        if ((w->cols[c].flags & STORAGE_MASK) == STORAGE_CONSTANT)
            col_defs_size += (uint32_t)type_size(w->cols[c].flags);
    }

    /* Calculate row length. */
    uint16_t row_length = 0;
    for (int c = 0; c < w->num_cols; c++) {
        if ((w->cols[c].flags & STORAGE_MASK) == STORAGE_PERROW)
            row_length += (uint16_t)type_size(w->cols[c].flags);
    }

    /* Build the data section: collect DATA blobs. */
    uint32_t data_section_size = 0;
    typedef struct {
        int row;
        int col;
        uint32_t offset;
    } DataRef;
    DataRef *drefs = calloc((size_t)(w->num_rows * w->num_cols), sizeof(DataRef));
    int dref_count = 0;

    for (int r = 0; r < w->num_rows; r++)
        for (int c = 0; c < w->num_cols; c++) {
            if ((w->cols[c].flags & STORAGE_MASK) != STORAGE_PERROW)
                continue;
            if ((w->cols[c].flags & TYPE_MASK) != TYPE_DATA)
                continue;
            const WCell *cell   = &w->cells[r * w->col_cap + c];
            drefs[dref_count++] = (DataRef){r, c, data_section_size};
            data_section_size += cell->data_len;
        }

    /* Layout:
       [0..3]   "@UTF"
       [4..7]   table_size (= total - 8)
       [8..11]  rows_offset     (relative to base+8)
       [12..15] strings_offset  (relative to base+8)
       [16..19] data_offset     (relative to base+8)
       [20..23] table_name_offset
       [24..25] num_columns
       [26..27] row_length
       [28..31] num_rows
       [32..]   column definitions
       [32+col_defs_size..] row data
       strings section
       data section  */

    uint32_t header_size    = 32;
    uint32_t rows_offset    = header_size + col_defs_size;
    uint32_t rows_size      = (uint32_t)w->num_rows * row_length;
    uint32_t strings_offset = rows_offset + rows_size;
    uint32_t data_offset    = strings_offset + sp.total;
    uint32_t table_size     = data_offset + data_section_size;
    size_t total_size       = (size_t)table_size + 8;

    uint8_t *buf = calloc(total_size, 1);
    if (!buf) {
        pool_free(&sp);
        free(drefs);
        return NULL;
    }

    /* Fixed header. */
    memcpy(buf, "@UTF", 4);
    write_be_u32(buf + 4, table_size);
    write_be_u32(buf + 8, rows_offset);
    write_be_u32(buf + 12, strings_offset);
    write_be_u32(buf + 16, data_offset);
    write_be_u32(buf + 20, pool_intern(&sp, w->table_name));
    write_be_u16(buf + 24, (uint16_t)w->num_cols);
    write_be_u16(buf + 26, row_length);
    write_be_u32(buf + 28, (uint32_t)w->num_rows);

    /* Column definitions. */
    uint8_t *cp = buf + 32;
    for (int c = 0; c < w->num_cols; c++) {
        const WColumn *col = &w->cols[c];
        *cp++              = col->flags;
        write_be_u32(cp, pool_intern(&sp, col->name));
        cp += 4;

        if ((col->flags & STORAGE_MASK) != STORAGE_CONSTANT)
            continue;

        int t  = col->flags & TYPE_MASK;
        int sz = type_size(col->flags);
        if (t == TYPE_STRING) {
            const char *s = col->const_str ? col->const_str : "";
            write_be_u32(cp, pool_intern(&sp, s));
            cp += 4;
        } else {
            uint64_t v = col->const_u64;
            switch (sz) {
            case 1:
                *cp = (uint8_t)v;
                break;
            case 2:
                write_be_u16(cp, (uint16_t)v);
                break;
            case 4:
                write_be_u32(cp, (uint32_t)v);
                break;
            case 8:
                write_be_u64(cp, v);
                break;
            }
            cp += sz;
        }
    }

    /* Row data. */
    uint8_t *rp = buf + 8 + rows_offset;
    for (int r = 0; r < w->num_rows; r++) {
        for (int c = 0; c < w->num_cols; c++) {
            if ((w->cols[c].flags & STORAGE_MASK) != STORAGE_PERROW)
                continue;
            const WCell *cell = &w->cells[r * w->col_cap + c];
            int t             = w->cols[c].flags & TYPE_MASK;
            int sz            = type_size(w->cols[c].flags);

            if (t == TYPE_STRING) {
                const char *s = cell->str ? cell->str : "";
                write_be_u32(rp, pool_intern(&sp, s));
                rp += 4;
            } else if (t == TYPE_DATA) {
                /* Find the data offset for this (row, col). */
                uint32_t doff = 0;
                for (int d = 0; d < dref_count; d++)
                    if (drefs[d].row == r && drefs[d].col == c) {
                        doff = drefs[d].offset;
                        break;
                    }
                write_be_u32(rp, doff);
                rp += 4;
                write_be_u32(rp, cell->data_len);
                rp += 4;
            } else {
                uint64_t v = cell->u64;
                switch (sz) {
                case 1:
                    *rp = (uint8_t)v;
                    break;
                case 2:
                    write_be_u16(rp, (uint16_t)v);
                    break;
                case 4:
                    write_be_u32(rp, (uint32_t)v);
                    break;
                case 8:
                    write_be_u64(rp, v);
                    break;
                }
                rp += sz;
            }
        }
    }

    /* Strings section. */
    uint8_t *strp = buf + 8 + strings_offset;
    for (int i = 0; i < sp.count; i++) {
        size_t slen = strlen(sp.strs[i]) + 1;
        memcpy(strp + sp.offs[i], sp.strs[i], slen);
    }

    /* Data section. */
    uint8_t *datp = buf + 8 + data_offset;
    for (int d = 0; d < dref_count; d++) {
        const WCell *cell = &w->cells[drefs[d].row * w->col_cap + drefs[d].col];
        if (cell->data && cell->data_len > 0)
            memcpy(datp + drefs[d].offset, cell->data, cell->data_len);
    }

    pool_free(&sp);
    free(drefs);
    *out_len = total_size;
    return buf;
}
