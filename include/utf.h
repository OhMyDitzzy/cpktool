#ifndef CPKTOOL_UTF_H
#define CPKTOOL_UTF_H

#include "io.h"
#include "types.h"

#include <stdbool.h>

/* Parse an @UTF table from the current stream position into dst.
   Returns true on success. The caller is responsible for calling utf_free. */
bool utf_read(Stream *s, UTF *dst);

/* Release all heap memory owned by a UTF table. */
void utf_free(UTF *utf);

/* Return the value cell for (row, column_name), or NULL if not found. */
Row *utf_get_cell(const UTF *utf, int row, const char *col_name);

/* Return the byte position of (row, column_name), or -1 if not found. */
int64_t utf_get_position(const UTF *utf, int row, const char *col_name);

/* Return the field width of (row, column_name), or 0 if not found. */
FieldWidth utf_get_width(const UTF *utf, int row, const char *col_name);

/* Read a uint64 column value with a type-appropriate sentinel for missing data.
   sentinel is returned when the column is absent or NULL. */
uint64_t utf_get_u64(const UTF *utf, int row, const char *col_name, uint64_t sentinel);

uint32_t utf_get_u32(const UTF *utf, int row, const char *col_name, uint32_t sentinel);
uint16_t utf_get_u16(const UTF *utf, int row, const char *col_name, uint16_t sentinel);

char *utf_get_str(const UTF *utf, int row, const char *col_name); /* may be NULL */
uint8_t *utf_get_data(const UTF *utf, int row, const char *col_name, uint32_t *out_len);

#endif /* CPKTOOL_UTF_H */
