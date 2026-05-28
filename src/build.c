#define _FILE_OFFSET_BITS 64
#define _POSIX_C_SOURCE 200809L
#include "build.h"

#include "cpk.h"
#include "types.h"
#include "utf_write.h"

#include <errno.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>

#ifdef _WIN32
#include <direct.h>
#include <windows.h>
#define PATH_SEP '\\'
#else
#include <dirent.h>
#define PATH_SEP '/'
#endif

#define DEFAULT_ALIGN 2048

/* A file entry collected during directory scan. */
typedef struct {
    char abs_path[4096]; /* absolute path on disk */
    char dir_name[512];  /* subdirectory relative to src_dir, "" if none */
    char file_name[512]; /* filename */
    int id;              /* numeric ID for ITOC mode; -1 if unknown */
    uint64_t size;       /* file size in bytes */
} SrcFile;

static int sf_cmp_id(const void *a, const void *b) {
    return ((const SrcFile *)a)->id - ((const SrcFile *)b)->id;
}

static int sf_cmp_path(const void *a, const void *b) {
    const SrcFile *sa = (const SrcFile *)a;
    const SrcFile *sb = (const SrcFile *)b;
    int dc            = strcmp(sa->dir_name, sb->dir_name);
    return dc ? dc : strcmp(sa->file_name, sb->file_name);
}

/* Return the file size, or 0 on error. */
static uint64_t file_size_of(const char *path) {
    struct stat st;
    if (stat(path, &st) != 0)
        return 0;
    return (uint64_t)st.st_size;
}

/* Parse a numeric ID from filenames produced by `cpktool extract`:
   "ID0042"  "ID0042/0042"  "0042"  -> 42
   Returns -1 if the name cannot be parsed as an ID. */
static int parse_id(const char *name) {
    const char *p = name;
    if (p[0] == 'I' && p[1] == 'D')
        p += 2;
    char *end;
    long v = strtol(p, &end, 10);
    if (end == p || *end != '\0')
        return -1;
    return (int)v;
}

/* Collect files from a directory tree.  Appends to *files / *count / *cap. */
static bool scan_dir(const char *base, const char *rel, SrcFile **files, int *count, int *cap) {
    char full[4096];
    if (rel[0])
        snprintf(full, sizeof(full), "%s%c%s", base, PATH_SEP, rel);
    else
        snprintf(full, sizeof(full), "%s", base);

#ifdef _WIN32
    char pat[4096];
    snprintf(pat, sizeof(pat), "%s\\*", full);
    WIN32_FIND_DATAA fd;
    HANDLE h = FindFirstFileA(pat, &fd);
    if (h == INVALID_HANDLE_VALUE)
        return false;
    do {
        if (fd.cFileName[0] == '.')
            continue;
        char child_rel[4096];
        if (rel[0])
            snprintf(child_rel, sizeof(child_rel), "%s\\%s", rel, fd.cFileName);
        else
            snprintf(child_rel, sizeof(child_rel), "%s", fd.cFileName);

        char child_abs[4096];
        snprintf(child_abs, sizeof(child_abs), "%s\\%s", full, fd.cFileName);

        if (fd.dwFileAttributes & FILE_ATTRIBUTE_DIRECTORY) {
            scan_dir(base, child_rel, files, count, cap);
        } else {
            if (*count == *cap) {
                *cap   = *cap ? *cap * 2 : 64;
                *files = realloc(*files, (size_t)*cap * sizeof(SrcFile));
            }
            SrcFile *sf = &(*files)[(*count)++];
            memset(sf, 0, sizeof(*sf));
            snprintf(sf->abs_path, sizeof(sf->abs_path), "%s", child_abs);
            snprintf(sf->dir_name, sizeof(sf->dir_name), "%s", rel);
            snprintf(sf->file_name, sizeof(sf->file_name), "%s", fd.cFileName);
            sf->id   = parse_id(fd.cFileName);
            sf->size = file_size_of(child_abs);
        }
    } while (FindNextFileA(h, &fd));
    FindClose(h);
#else
    DIR *d = opendir(full);
    if (!d) {
        fprintf(stderr, "error: cannot open dir %s: %s\n", full, strerror(errno));
        return false;
    }

    struct dirent *ent;
    while ((ent = readdir(d))) {
        if (ent->d_name[0] == '.')
            continue;

        char child_abs[4096];
        snprintf(child_abs, sizeof(child_abs), "%s/%s", full, ent->d_name);

        char child_rel[4096];
        if (rel[0])
            snprintf(child_rel, sizeof(child_rel), "%s/%s", rel, ent->d_name);
        else
            snprintf(child_rel, sizeof(child_rel), "%s", ent->d_name);

        struct stat st;
        if (stat(child_abs, &st) != 0)
            continue;

        if (S_ISDIR(st.st_mode)) {
            scan_dir(base, child_rel, files, count, cap);
        } else {
            if (*count == *cap) {
                *cap   = *cap ? *cap * 2 : 64;
                *files = realloc(*files, (size_t)*cap * sizeof(SrcFile));
            }
            SrcFile *sf = &(*files)[(*count)++];
            memset(sf, 0, sizeof(*sf));
            snprintf(sf->abs_path, sizeof(sf->abs_path), "%s", child_abs);
            snprintf(sf->dir_name, sizeof(sf->dir_name), "%s", rel);
            snprintf(sf->file_name, sizeof(sf->file_name), "%s", ent->d_name);
            sf->id   = parse_id(ent->d_name);
            sf->size = (uint64_t)st.st_size;
        }
    }
    closedir(d);
#endif
    return true;
}

/* Write a CPK section framing: magic(4) + unk(u32 LE) + size(u64 LE) + payload.
   Pads to the next multiple of align bytes. */
static bool write_section(FILE *fp, const char *magic, uint32_t align, const uint8_t *payload,
                          size_t payload_len, bool encrypt) {
    uint8_t *enc_buf    = NULL;
    const uint8_t *data = payload;

    if (encrypt) {
        enc_buf = malloc(payload_len);
        if (!enc_buf)
            return false;
        cpk_crypt_utf(payload, enc_buf, payload_len);
        data = enc_buf;
    }

    /* magic */
    if (fwrite(magic, 1, 4, fp) != 4)
        goto fail;

    /* unk = 0xFF (little-endian u32) */
    uint8_t hdr[12];
    hdr[0] = 0xFF;
    hdr[1] = 0;
    hdr[2] = 0;
    hdr[3] = 0;
    /* payload size (little-endian u64) */
    uint64_t sz = (uint64_t)payload_len;
    hdr[4]      = (uint8_t)sz;
    hdr[5]      = (uint8_t)(sz >> 8);
    hdr[6]      = (uint8_t)(sz >> 16);
    hdr[7]      = (uint8_t)(sz >> 24);
    hdr[8]      = (uint8_t)(sz >> 32);
    hdr[9]      = (uint8_t)(sz >> 40);
    hdr[10]     = (uint8_t)(sz >> 48);
    hdr[11]     = (uint8_t)(sz >> 56);
    if (fwrite(hdr, 1, 12, fp) != 12)
        goto fail;
    if (fwrite(data, 1, payload_len, fp) != payload_len)
        goto fail;

    /* Padding */
    long pos = ftell(fp);
    if (pos < 0)
        goto fail;
    size_t rem = ((size_t)pos % align);
    if (rem > 0) {
        size_t pad                       = align - rem;
        static const uint8_t zeros[4096] = {0};
        while (pad > 0) {
            size_t chunk = pad < sizeof(zeros) ? pad : sizeof(zeros);
            fwrite(zeros, 1, chunk, fp);
            pad -= chunk;
        }
    }

    free(enc_buf);
    return true;
fail:
    free(enc_buf);
    return false;
}

/* Write the CRI copyright string that appears at 0x7FA in the CPK header. */
static void write_cpk_copyright(FILE *fp) {
    long pos    = ftell(fp);
    long target = 0x7FA;
    if (pos > target)
        return; /* already past it */
    size_t pad                       = (size_t)(target - pos);
    static const uint8_t zeros[4096] = {0};
    fwrite(zeros, 1, pad, fp);
    fwrite("(c)CRI", 1, 6, fp);
}

/* Copy a file from src_path to fp at the current position.
   Returns bytes written, or -1 on error. */
static int64_t copy_file(FILE *fp, const char *src_path) {
    FILE *src = fopen(src_path, "rb");
    if (!src) {
        fprintf(stderr, "error: cannot open %s: %s\n", src_path, strerror(errno));
        return -1;
    }
    uint8_t buf[65536];
    int64_t total = 0;
    size_t n;
    while ((n = fread(buf, 1, sizeof(buf), src)) > 0) {
        if (fwrite(buf, 1, n, fp) != n) {
            fclose(src);
            return -1;
        }
        total += (int64_t)n;
    }
    fclose(src);
    return total;
}

/* Align fp to the next multiple of `align` by writing zero bytes. */
static void align_fp(FILE *fp, uint32_t align) {
    long pos   = ftell(fp);
    size_t rem = (size_t)((long)align - (pos % (long)align));
    if (rem < (size_t)align) {
        static const uint8_t z[4096] = {0};
        while (rem > 0) {
            size_t c = rem < sizeof(z) ? rem : sizeof(z);
            fwrite(z, 1, c, fp);
            rem -= c;
        }
    }
}

/* Compute the offset that the content section will start at given the total
   size of the headers (CPK + TOC/ITOC + ETOC) all padded to `align`. */
static uint64_t compute_content_offset(size_t cpk_pkt, size_t toc_pkt, size_t etoc_pkt,
                                       uint32_t align) {
    /* CPK header is always padded to 0x800. */
    uint64_t off = 0x800;
    /* TOC/ITOC section. */
    size_t toc_raw = 4 + 12 + toc_pkt; /* magic + framing + payload */
    off += toc_raw;
    if (off % align)
        off += align - (off % align);
    /* ETOC section (only for TOC mode). */
    if (etoc_pkt > 0) {
        size_t etoc_raw = 4 + 12 + etoc_pkt;
        off += etoc_raw;
        if (off % align)
            off += align - (off % align);
    }
    (void)cpk_pkt;
    return off;
}

/* Build ITOC layout: compute per-file offsets and build DataL/DataH tables. */
static bool build_itoc(const SrcFile *files, int count, uint32_t align, uint64_t content_offset,
                       uint8_t **out_itoc_pkt, size_t *out_itoc_len) {
    /* Split into small (size ≤ 65535) and large (size > 65535) sets. */
    UtfWriter *wl = utfw_new("DataL");
    utfw_add_col_perrow(wl, "ID", TYPE_2BYTE);
    utfw_add_col_perrow(wl, "FileSize", TYPE_2BYTE);
    utfw_add_col_perrow(wl, "ExtractSize", TYPE_2BYTE);

    UtfWriter *wh = utfw_new("DataH");
    utfw_add_col_perrow(wh, "ID", TYPE_2BYTE);
    utfw_add_col_perrow(wh, "FileSize", TYPE_4BYTE);
    utfw_add_col_perrow(wh, "ExtractSize", TYPE_4BYTE);

    for (int i = 0; i < count; i++) {
        if (files[i].size <= 65535) {
            int r = utfw_add_row(wl);
            utfw_set_u16(wl, r, "ID", (uint16_t)files[i].id);
            utfw_set_u16(wl, r, "FileSize", (uint16_t)files[i].size);
            utfw_set_u16(wl, r, "ExtractSize", (uint16_t)files[i].size);
        } else {
            int r = utfw_add_row(wh);
            utfw_set_u16(wh, r, "ID", (uint16_t)files[i].id);
            utfw_set_u32(wh, r, "FileSize", (uint32_t)files[i].size);
            utfw_set_u32(wh, r, "ExtractSize", (uint32_t)files[i].size);
        }
    }

    size_t dl_len = 0, dh_len = 0;
    uint8_t *dl_buf = utfw_serialize(wl, &dl_len);
    uint8_t *dh_buf = utfw_serialize(wh, &dh_len);
    utfw_free(wl);
    utfw_free(wh);

    if (!dl_buf || !dh_buf) {
        free(dl_buf);
        free(dh_buf);
        return false;
    }

    UtfWriter *wi = utfw_new("CpkItocInfo");
    utfw_add_col_perrow(wi, "DataL", TYPE_DATA);
    utfw_add_col_perrow(wi, "DataH", TYPE_DATA);

    int r = utfw_add_row(wi);
    utfw_set_data(wi, r, "DataL", dl_buf, (uint32_t)dl_len);
    utfw_set_data(wi, r, "DataH", dh_buf, (uint32_t)dh_len);

    *out_itoc_pkt = utfw_serialize(wi, out_itoc_len);
    utfw_free(wi);

    (void)content_offset;
    (void)align;
    return *out_itoc_pkt != NULL;
}

/* Build TOC + ETOC for named-file mode. */
static bool build_toc(const SrcFile *files, int count, uint64_t content_offset, uint64_t toc_offset,
                      uint64_t *file_offsets, uint8_t **out_toc_pkt, size_t *out_toc_len,
                      uint8_t **out_etoc_pkt, size_t *out_etoc_len, uint32_t align) {
    UtfWriter *wt = utfw_new("CpkTocInfo");
    utfw_add_col_perrow(wt, "DirName", TYPE_STRING);
    utfw_add_col_perrow(wt, "FileName", TYPE_STRING);
    utfw_add_col_perrow(wt, "FileSize", TYPE_4BYTE);
    utfw_add_col_perrow(wt, "ExtractSize", TYPE_4BYTE);
    utfw_add_col_perrow(wt, "FileOffset", TYPE_8BYTE);
    utfw_add_col_perrow(wt, "ID", TYPE_2BYTE);
    utfw_add_col_perrow(wt, "UserString", TYPE_STRING);

    /* TOC file offsets are stored relative to the smaller of
       content_offset and toc_offset. */
    uint64_t base = content_offset < toc_offset ? content_offset : toc_offset;

    uint64_t cur = content_offset;
    for (int i = 0; i < count; i++) {
        file_offsets[i] = cur;
        int r           = utfw_add_row(wt);
        utfw_set_str(wt, r, "DirName", files[i].dir_name);
        utfw_set_str(wt, r, "FileName", files[i].file_name);
        utfw_set_u32(wt, r, "FileSize", (uint32_t)files[i].size);
        utfw_set_u32(wt, r, "ExtractSize", (uint32_t)files[i].size);
        utfw_set_u64(wt, r, "FileOffset", cur - base);
        utfw_set_u16(wt, r, "ID", (uint16_t)i);
        utfw_set_str(wt, r, "UserString", "");

        cur += files[i].size;
        if (cur % align)
            cur += align - (cur % align);
    }

    *out_toc_pkt = utfw_serialize(wt, out_toc_len);
    utfw_free(wt);
    if (!*out_toc_pkt)
        return false;

    /* ETOC: one row per file, minimal content. */
    UtfWriter *we = utfw_new("CpkEtocInfo");
    utfw_add_col_perrow(we, "UpdateDateTime", TYPE_8BYTE);
    utfw_add_col_perrow(we, "LocalDir", TYPE_STRING);
    for (int i = 0; i < count; i++) {
        int r = utfw_add_row(we);
        utfw_set_u64(we, r, "UpdateDateTime", 0);
        utfw_set_str(we, r, "LocalDir", "");
    }
    *out_etoc_pkt = utfw_serialize(we, out_etoc_len);
    utfw_free(we);
    return *out_etoc_pkt != NULL;
}

int cpk_build(const char *src_dir, const char *out_path, const BuildOptions *opts) {
    BuildOptions def = {BUILD_MODE_AUTO, DEFAULT_ALIGN, false, false};
    if (!opts)
        opts = &def;

    uint32_t align = opts->align ? opts->align : DEFAULT_ALIGN;

    /* Scan source directory. */
    SrcFile *files = NULL;
    int count = 0, cap = 0;
    if (!scan_dir(src_dir, "", &files, &count, &cap) || count == 0) {
        fprintf(stderr, "error: no files found in %s\n", src_dir);
        free(files);
        return 1;
    }

    /* Determine build mode. */
    BuildMode mode = opts->mode;
    if (mode == BUILD_MODE_AUTO) {
        mode = BUILD_MODE_ITOC;
        for (int i = 0; i < count; i++)
            if (files[i].id < 0) {
                mode = BUILD_MODE_TOC;
                break;
            }
    }

    if (mode == BUILD_MODE_ITOC) {
        for (int i = 0; i < count; i++) {
            if (files[i].id < 0) {
                fprintf(stderr,
                        "error: ITOC mode requires numeric IDs; "
                        "'%s' is not parseable as an ID\n",
                        files[i].file_name);
                free(files);
                return 1;
            }
        }
        qsort(files, (size_t)count, sizeof(SrcFile), sf_cmp_id);
    } else {
        qsort(files, (size_t)count, sizeof(SrcFile), sf_cmp_path);
    }

    printf("build: mode=%s  files=%d  align=%u\n", mode == BUILD_MODE_ITOC ? "ITOC" : "TOC", count,
           align);

    /* First pass: estimate header sizes to find content_offset.
       We serialise TOC/ITOC once with placeholder offsets, then re-serialise
       with the real offsets after we know where content starts. */

    uint8_t *toc_pkt       = NULL;
    size_t toc_len         = 0;
    uint8_t *etoc_pkt      = NULL;
    size_t etoc_len        = 0;
    uint8_t *itoc_pkt      = NULL;
    size_t itoc_len        = 0;
    uint64_t *file_offsets = calloc((size_t)count, sizeof(uint64_t));
    if (!file_offsets) {
        free(files);
        return 1;
    }

    uint64_t toc_section_offset  = 0x800;
    uint64_t etoc_section_offset = OFFSET_INVALID;
    uint64_t itoc_section_offset = OFFSET_INVALID;
    uint64_t content_offset;

    if (mode == BUILD_MODE_ITOC) {
        itoc_section_offset = 0x800;
        if (!build_itoc(files, count, align, 0, &itoc_pkt, &itoc_len)) {
            free(files);
            free(file_offsets);
            return 1;
        }
        content_offset = compute_content_offset(0, itoc_len, 0, align);
        /* ITOC offsets are not stored in the table; recompute file_offsets. */
        uint64_t cur = content_offset;
        for (int i = 0; i < count; i++) {
            file_offsets[i] = cur;
            cur += files[i].size;
            if (cur % align)
                cur += align - (cur % align);
        }
    } else {
        toc_section_offset = 0x800;
        /* Estimate content_offset with a placeholder. */
        if (!build_toc(files, count, 0x800 * 4, toc_section_offset, file_offsets, &toc_pkt,
                       &toc_len, &etoc_pkt, &etoc_len, align)) {
            free(files);
            free(file_offsets);
            return 1;
        }
        content_offset      = compute_content_offset(0, toc_len, etoc_len, align);
        etoc_section_offset = toc_section_offset + 4 + 12 + toc_len;
        size_t rem          = (size_t)(etoc_section_offset % align);
        if (rem)
            etoc_section_offset += align - rem;

        /* Re-build TOC with real content_offset. */
        free(toc_pkt);
        free(etoc_pkt);
        toc_pkt  = NULL;
        etoc_pkt = NULL;
        if (!build_toc(files, count, content_offset, toc_section_offset, file_offsets, &toc_pkt,
                       &toc_len, &etoc_pkt, &etoc_len, align)) {
            free(files);
            free(file_offsets);
            return 1;
        }
    }

    /* Build CPK header table. */
    UtfWriter *wc = utfw_new("CpkHeader");
    utfw_add_col_perrow(wc, "TocOffset", TYPE_8BYTE);
    utfw_add_col_perrow(wc, "EtocOffset", TYPE_8BYTE);
    utfw_add_col_perrow(wc, "ItocOffset", TYPE_8BYTE);
    utfw_add_col_perrow(wc, "GtocOffset", TYPE_8BYTE);
    utfw_add_col_perrow(wc, "ContentOffset", TYPE_8BYTE);
    utfw_add_col_perrow(wc, "Files", TYPE_4BYTE);
    utfw_add_col_const_u16(wc, "Align", (uint16_t)align);
    utfw_add_col_const_u32(wc, "CpkMode", mode == BUILD_MODE_ITOC ? 2u : 0u);
    utfw_add_col_const_str(wc, "Comment", "");
    utfw_add_col_const_str(wc, "Tvers", "");

    int r = utfw_add_row(wc);
    utfw_set_u64(wc, r, "TocOffset", mode == BUILD_MODE_TOC ? toc_section_offset : OFFSET_INVALID);
    utfw_set_u64(wc, r, "EtocOffset", etoc_section_offset);
    utfw_set_u64(wc, r, "ItocOffset",
                 mode == BUILD_MODE_ITOC ? itoc_section_offset : OFFSET_INVALID);
    utfw_set_u64(wc, r, "GtocOffset", OFFSET_INVALID);
    utfw_set_u64(wc, r, "ContentOffset", content_offset);
    utfw_set_u32(wc, r, "Files", (uint32_t)count);

    size_t cpk_len   = 0;
    uint8_t *cpk_pkt = utfw_serialize(wc, &cpk_len);
    utfw_free(wc);

    if (!cpk_pkt) {
        fprintf(stderr, "error: failed to build CPK header\n");
        goto fail;
    }

    /* Write output file. */
    FILE *fp = fopen(out_path, "wb");
    if (!fp) {
        fprintf(stderr, "error: cannot create %s: %s\n", out_path, strerror(errno));
        goto fail;
    }

    /* CPK header section (always padded to 0x800). */
    if (!write_section(fp, "CPK ", 4, cpk_pkt, cpk_len, opts->encrypt))
        goto write_fail;
    write_cpk_copyright(fp);
    /* Pad to 0x800. */
    {
        long pos = ftell(fp);
        if (pos < 0x800) {
            size_t pad                   = (size_t)(0x800 - pos);
            static const uint8_t z[4096] = {0};
            fwrite(z, 1, pad, fp);
        }
    }

    /* TOC or ITOC section. */
    if (mode == BUILD_MODE_ITOC) {
        if (!write_section(fp, "ITOC", align, itoc_pkt, itoc_len, opts->encrypt))
            goto write_fail;
    } else {
        if (!write_section(fp, "TOC ", align, toc_pkt, toc_len, opts->encrypt))
            goto write_fail;
    }

    /* ETOC section (TOC mode only). */
    if (mode == BUILD_MODE_TOC && etoc_pkt) {
        /* Seek to exact etoc_section_offset. */
        if (fseeko(fp, (off_t)etoc_section_offset, SEEK_SET) != 0)
            goto write_fail;
        if (!write_section(fp, "ETOC", align, etoc_pkt, etoc_len, opts->encrypt))
            goto write_fail;
    }

    /* Content area. */
    if (fseeko(fp, (off_t)content_offset, SEEK_SET) != 0)
        goto write_fail;

    for (int i = 0; i < count; i++) {
        long cur = ftell(fp);
        if ((uint64_t)cur != file_offsets[i]) {
            if (fseeko(fp, (off_t)file_offsets[i], SEEK_SET) != 0)
                goto write_fail;
        }

        int64_t written = copy_file(fp, files[i].abs_path);
        if (written < 0)
            goto write_fail;

        if (opts->verbose)
            printf("  add: %s/%s (%lld bytes)\n", files[i].dir_name[0] ? files[i].dir_name : ".",
                   files[i].file_name, (long long)written);

        align_fp(fp, align);
    }

    fclose(fp);
    printf("build: wrote %s\n", out_path);

    free(cpk_pkt);
    free(toc_pkt);
    free(etoc_pkt);
    free(itoc_pkt);
    free(file_offsets);
    free(files);
    return 0;

write_fail:
    fprintf(stderr, "error: write failed: %s\n", strerror(errno));
    fclose(fp);
fail:
    free(cpk_pkt);
    free(toc_pkt);
    free(etoc_pkt);
    free(itoc_pkt);
    free(file_offsets);
    free(files);
    return 1;
}
