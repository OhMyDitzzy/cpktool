#ifndef CPKTOOL_UTF_WRITE_H
#define CPKTOOL_UTF_WRITE_H

#include "types.h"

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

/*
 * Mutable @UTF table builder.
 *
 * Workflow:
 *   1. utfw_new()
 *   2. utfw_add_col_*() for each column  (all columns before first row)
 *   3. utfw_add_row() -> row index
 *   4. utfw_set_*() for each PERROW cell
 *   5. utfw_serialize() -> raw @UTF bytes ready to wrap in a CPK packet
 *   6. utfw_free()
 */

typedef struct UtfWriter UtfWriter;

/* Create a new empty table with the given table name. */
UtfWriter *utfw_new(const char *table_name);

/* Release all memory owned by the writer. */
void utfw_free(UtfWriter *w);

/* Add column definitions.  All columns must be added before any rows. */
void utfw_add_col_perrow(UtfWriter *w, const char *name, int type);
void utfw_add_col_zero(UtfWriter *w, const char *name, int type);
void utfw_add_col_const_u8(UtfWriter *w, const char *name, uint8_t v);
void utfw_add_col_const_u16(UtfWriter *w, const char *name, uint16_t v);
void utfw_add_col_const_u32(UtfWriter *w, const char *name, uint32_t v);
void utfw_add_col_const_u64(UtfWriter *w, const char *name, uint64_t v);
void utfw_add_col_const_str(UtfWriter *w, const char *name, const char *s);

/* Append a new row.  Returns the row index (0-based). */
int utfw_add_row(UtfWriter *w);

/* Set PERROW cell values.  col_name must match a PERROW column. */
void utfw_set_u8(UtfWriter *w, int row, const char *col, uint8_t v);
void utfw_set_u16(UtfWriter *w, int row, const char *col, uint16_t v);
void utfw_set_u32(UtfWriter *w, int row, const char *col, uint32_t v);
void utfw_set_u64(UtfWriter *w, int row, const char *col, uint64_t v);
void utfw_set_str(UtfWriter *w, int row, const char *col, const char *s);

/* For TYPE_DATA columns, pass a heap-allocated buffer; the writer takes
   ownership and will free it when utfw_free() is called. */
void utfw_set_data(UtfWriter *w, int row, const char *col, uint8_t *data, uint32_t len);

/* Serialize the table to a new heap-allocated @UTF byte buffer.
 *out_len receives the buffer length.  Caller must free. */
uint8_t *utfw_serialize(const UtfWriter *w, size_t *out_len);

#endif /* CPKTOOL_UTF_WRITE_H */
