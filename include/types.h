#ifndef CPKTOOL_TYPES_H
#define CPKTOOL_TYPES_H

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

/* Column storage and type flags from the @UTF table spec. */
typedef enum {
    STORAGE_MASK     = 0xF0,
    STORAGE_NONE     = 0x00,
    STORAGE_ZERO     = 0x10,
    STORAGE_CONSTANT = 0x30,
    STORAGE_PERROW   = 0x50,

    TYPE_MASK   = 0x0F,
    TYPE_1BYTE  = 0x00,
    TYPE_1BYTE2 = 0x01,
    TYPE_2BYTE  = 0x02,
    TYPE_2BYTE2 = 0x03,
    TYPE_4BYTE  = 0x04,
    TYPE_4BYTE2 = 0x05,
    TYPE_8BYTE  = 0x06,
    TYPE_8BYTE2 = 0x07,
    TYPE_FLOAT  = 0x08,
    TYPE_STRING = 0x0A,
    TYPE_DATA   = 0x0B,
} ColumnFlags;

/* Runtime value container for a single UTF cell. */
typedef struct {
    int type;
    int64_t position; /* byte offset of this value in the source stream */

    uint8_t u8;
    uint16_t u16;
    uint32_t u32;
    uint64_t u64;
    float f32;

    char *str;     /* heap-allocated, NULL if unused */
    uint8_t *data; /* heap-allocated blob, NULL if unused */
    uint32_t data_len;
} Row;

typedef struct {
    uint8_t flags;
    char *name; /* heap-allocated */
} Column;

/* A single parsed @UTF table. */
typedef struct {
    int32_t table_size;
    int64_t rows_offset;
    int64_t strings_offset;
    int64_t data_offset;
    int32_t table_name;
    int16_t num_columns;
    int16_t row_length;
    int32_t num_rows;

    Column *columns; /* [num_columns] */
    Row **rows;      /* [num_rows][num_columns] */
} UTF;

/* Identifies which top-level table a file entry originated from. */
typedef enum {
    TOC_NONE = 0,
    TOC_CPK,
    TOC_TOC,
    TOC_ITOC,
    TOC_ETOC,
    TOC_GTOC,
} TocOrigin;

/* The "CONTENT" sentinel marks an offset entry, not an actual file. */
typedef enum {
    FTYPE_UNKNOWN = 0,
    FTYPE_CPK,
    FTYPE_HDR,
    FTYPE_FILE,
    FTYPE_CONTENT,
} FileType;

/* Runtime width of a size or offset field so we can write it back correctly. */
typedef enum {
    FIELD_U8  = 1,
    FIELD_U16 = 2,
    FIELD_U32 = 4,
    FIELD_U64 = 8,
    FIELD_F32 = 0,
} FieldWidth;

typedef struct {
    char *dir_name; /* NULL if absent */
    char *file_name;

    uint64_t file_size;
    int64_t file_size_pos;
    FieldWidth file_size_width;

    uint64_t extract_size;
    int64_t extract_size_pos;
    FieldWidth extract_size_width;

    uint64_t file_offset;
    int64_t file_offset_pos;
    FieldWidth file_offset_width;

    uint64_t base_offset; /* add_offset used when computing absolute positions */

    int id;
    char *user_string; /* NULL if absent */
    char *local_dir;   /* NULL if absent */
    uint64_t update_datetime;

    TocOrigin toc_origin;
    FileType file_type;
    bool encrypted;
} FileEntry;

/* Top-level CPK state shared across all parse and write functions. */
typedef struct {
    FileEntry *file_table;
    size_t file_table_len;
    size_t file_table_cap;

    uint8_t *cpk_packet;
    size_t cpk_packet_len;
    uint8_t *toc_packet;
    size_t toc_packet_len;
    uint8_t *itoc_packet;
    size_t itoc_packet_len;
    uint8_t *etoc_packet;
    size_t etoc_packet_len;
    uint8_t *gtoc_packet;
    size_t gtoc_packet_len;

    uint64_t toc_offset;
    uint64_t etoc_offset;
    uint64_t itoc_offset;
    uint64_t gtoc_offset;
    uint64_t content_offset;

    bool utf_encrypted;
} CPK;

#define OFFSET_INVALID UINT64_C(0xFFFFFFFFFFFFFFFF)

#endif /* CPKTOOL_TYPES_H */
