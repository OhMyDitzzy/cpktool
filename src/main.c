#define _FILE_OFFSET_BITS 64
#define _POSIX_C_SOURCE 200809L
#include "cpk.h"
#include "utf.h"
#include "io.h"
#include "types.h"
#include "build.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <errno.h>

#ifdef _WIN32
#  include <direct.h>
#  include <io.h>
#  define mkdir(p, m) _mkdir(p)
#  define PATH_SEP '\\'
#else
#  include <sys/stat.h>
#  include <unistd.h>
#  define PATH_SEP '/'
#endif

#define TOOL_NAME    "cpktool"
#define TOOL_VERSION "1.1.0"

/* Filename naming convention when extracting ITOC archives (no original names). */
typedef enum {
    NAMING_ID,          /* 0001              */
    NAMING_ID_PREFIX,   /* ID0001            (default) */
    NAMING_ID_DIR,      /* ID0001/0001       sub-directory per ID */
} NamingMode;

static void usage_list(void) {
    fprintf(stderr,
        "usage: " TOOL_NAME " list <archive.cpk> [options]\n"
        "\n"
        "  -c, --compact     one line per file, no header\n"
        "  -s, --sort-size   sort by file size descending\n"
        "  -f, --filter STR  only show entries whose path contains STR\n"
    );
}

static void usage_extract(void) {
    fprintf(stderr,
        "usage: " TOOL_NAME " extract <archive.cpk> [output_dir] [options]\n"
        "\n"
        "  -n, --naming MODE   filename mode for ID-only archives:\n"
        "                        id        plain number   (0001)\n"
        "                        prefix    ID-prefixed    (ID0001)  [default]\n"
        "                        dir       ID sub-dir     (ID0001/0001)\n"
        "  -d, --no-decomp     skip CRILAYLA decompression\n"
        "  -q, --quiet         suppress per-file log lines\n"
    );
}

static void usage_replace(void) {
    fprintf(stderr,
        "usage: " TOOL_NAME " replace <archive.cpk> <entry> <new_file> [options]\n"
        "\n"
        "  <entry>  path as shown by list (e.g. 'data/file.bin' or 'ID0042')\n"
        "  -f, --force   allow replacement even if new file is smaller (pads with zeros)\n"
    );
}

static void usage(void) {
    fprintf(stderr,
        TOOL_NAME " " TOOL_VERSION " — CRI CPK archive tool\n"
        "\n"
        "usage: " TOOL_NAME " <command> [args] [options]\n"
        "\n"
        "commands:\n"
        "  list    <archive.cpk>                        list archive contents\n"
        "  extract <archive.cpk> [output_dir]           extract all files\n"
        "  replace <archive.cpk> <entry> <new_file>     replace one file in-place\n"
        "  info    <archive.cpk>                        print archive header fields\n"
        "  build   <src_dir> <output.cpk>               build CPK from directory\n"
        "\n"
        "run '" TOOL_NAME " <command> --help' for per-command options\n"
        "\nsee README.md or https://github.com/OhMyDitzzy/cpktool for more information\n"
    );
}

static int mkdirs(const char *path) {
    char tmp[4096];
    snprintf(tmp, sizeof(tmp), "%s", path);
    size_t len = strlen(tmp);
    if (len > 0 && tmp[len - 1] == PATH_SEP)
        tmp[--len] = '\0';
    for (size_t i = 1; i <= len; i++) {
        if (tmp[i] == PATH_SEP || tmp[i] == '\0') {
            char saved = tmp[i];
            tmp[i] = '\0';
#ifdef _WIN32
            _mkdir(tmp);
#else
            mkdir(tmp, 0755);
#endif
            tmp[i] = saved;
        }
    }
    return 0;
}

static bool write_file(const char *path, const uint8_t *buf, size_t len) {
    char parent[4096];
    snprintf(parent, sizeof(parent), "%s", path);
    char *sep = strrchr(parent, PATH_SEP);
    if (sep) { *sep = '\0'; mkdirs(parent); }

    FILE *fp = fopen(path, "wb");
    if (!fp) {
        fprintf(stderr, "error: cannot open %s for writing: %s\n", path, strerror(errno));
        return false;
    }
    bool ok = fwrite(buf, 1, len, fp) == len;
    fclose(fp);
    if (!ok) fprintf(stderr, "error: short write to %s\n", path);
    return ok;
}

/* Build the output filename for an entry.
   For ITOC entries (no filename) the naming mode controls the format.
   For TOC entries the original dir/filename is always used. */
static void build_out_path(char *dst, size_t dst_len,
                           const char *out_dir, const FileEntry *e,
                           NamingMode naming) {
    bool has_name = e->file_name && e->file_name[0]
                    && strcmp(e->file_name, "0000") != 0
                    /* ITOC synthesised names are pure digits */
                    && e->toc_origin != TOC_ITOC;

    if (has_name) {
        /* TOC entry with real directory/filename. */
        if (e->dir_name && e->dir_name[0])
            snprintf(dst, dst_len, "%s%c%s%c%s",
                     out_dir, PATH_SEP, e->dir_name, PATH_SEP, e->file_name);
        else
            snprintf(dst, dst_len, "%s%c%s", out_dir, PATH_SEP, e->file_name);
        return;
    }

    /* ITOC / anonymous entry — apply naming mode. */
    switch (naming) {
        case NAMING_ID:
            snprintf(dst, dst_len, "%s%c%04d", out_dir, PATH_SEP, e->id);
            break;
        case NAMING_ID_PREFIX:
        default:
            snprintf(dst, dst_len, "%s%cID%04d", out_dir, PATH_SEP, e->id);
            break;
        case NAMING_ID_DIR:
            snprintf(dst, dst_len, "%s%cID%04d%c%04d",
                     out_dir, PATH_SEP, e->id, PATH_SEP, e->id);
            break;
    }
}

/* Also used by list to show the canonical name for an entry. */
static void build_entry_name(char *dst, size_t dst_len,
                             const FileEntry *e, NamingMode naming) {
    bool has_name = e->file_name && e->file_name[0]
                    && e->toc_origin != TOC_ITOC;

    if (has_name) {
        if (e->dir_name && e->dir_name[0])
            snprintf(dst, dst_len, "%s/%s", e->dir_name, e->file_name);
        else
            snprintf(dst, dst_len, "%s", e->file_name);
        return;
    }

    switch (naming) {
        case NAMING_ID:        snprintf(dst, dst_len, "%04d",    e->id); break;
        case NAMING_ID_PREFIX: snprintf(dst, dst_len, "ID%04d",  e->id); break;
        case NAMING_ID_DIR:    snprintf(dst, dst_len, "ID%04d/%04d", e->id, e->id); break;
        default:               snprintf(dst, dst_len, "ID%04d",  e->id); break;
    }
}

static int cmp_by_size_desc(const void *a, const void *b) {
    const FileEntry *ea = (const FileEntry *)a;
    const FileEntry *eb = (const FileEntry *)b;
    if (eb->file_size > ea->file_size) return  1;
    if (eb->file_size < ea->file_size) return -1;
    return 0;
}

static int cmd_list(int argc, char **argv) {
    if (argc < 1) { usage_list(); return 1; }

    const char *cpk_path  = NULL;
    bool        compact   = false;
    bool        sort_size = false;
    const char *filter    = NULL;
    NamingMode  naming    = NAMING_ID_PREFIX;

    for (int i = 0; i < argc; i++) {
        if (strcmp(argv[i], "--help") == 0 || strcmp(argv[i], "-h") == 0)
            { usage_list(); return 0; }
        else if (strcmp(argv[i], "-c") == 0 || strcmp(argv[i], "--compact") == 0)
            compact = true;
        else if (strcmp(argv[i], "-s") == 0 || strcmp(argv[i], "--sort-size") == 0)
            sort_size = true;
        else if ((strcmp(argv[i], "-f") == 0 || strcmp(argv[i], "--filter") == 0) && i+1 < argc)
            filter = argv[++i];
        else if (!cpk_path)
            cpk_path = argv[i];
    }

    if (!cpk_path) { usage_list(); return 1; }

    CPK *cpk = cpk_new();
    if (!cpk) { fprintf(stderr, "error: out of memory\n"); return 1; }
    if (!cpk_read(cpk, argv[0])) { cpk_free(cpk); return 1; }

    /* Collect file entries into a local array so we can sort. */
    size_t count = 0;
    for (size_t i = 0; i < cpk->file_table_len; i++)
        if (cpk->file_table[i].file_type == FTYPE_FILE) count++;

    FileEntry *entries = malloc(count * sizeof(FileEntry));
    if (!entries) { cpk_free(cpk); return 1; }
    size_t j = 0;
    for (size_t i = 0; i < cpk->file_table_len; i++)
        if (cpk->file_table[i].file_type == FTYPE_FILE)
            entries[j++] = cpk->file_table[i];

    if (sort_size)
        qsort(entries, count, sizeof(FileEntry), cmp_by_size_desc);

    if (!compact) {
        printf("%-8s  %-12s  %-12s  %-18s  %s\n",
               "ID", "FileSize", "ExtractSize", "Offset", "Path");
        printf("%-8s  %-12s  %-12s  %-18s  %s\n",
               "--------", "------------", "------------", "------------------", "----");
    }

    size_t shown = 0;
    for (size_t i = 0; i < count; i++) {
        const FileEntry *e = &entries[i];

        char name[4096];
        build_entry_name(name, sizeof(name), e, naming);

        if (filter && !strstr(name, filter)) continue;

        if (compact) {
            printf("%s\n", name);
        } else {
            printf("%-8d  %-12llu  %-12llu  0x%-16llx  %s\n",
                   e->id,
                   (unsigned long long)e->file_size,
                   (unsigned long long)e->extract_size,
                   (unsigned long long)e->file_offset,
                   name);
        }
        shown++;
    }

    if (!compact)
        printf("\ntotal: %zu entries\n", shown);

    free(entries);
    cpk_free(cpk);
    return 0;
}

static int cmd_extract(int argc, char **argv) {
    if (argc < 1) { usage_extract(); return 1; }

    const char *cpk_path  = NULL;
    const char *out_dir   = NULL;
    NamingMode  naming    = NAMING_ID_PREFIX;
    bool        no_decomp = false;
    bool        quiet     = false;

    for (int i = 0; i < argc; i++) {
        if (strcmp(argv[i], "--help") == 0 || strcmp(argv[i], "-h") == 0)
            { usage_extract(); return 0; }
        else if (strcmp(argv[i], "-d") == 0 || strcmp(argv[i], "--no-decomp") == 0)
            no_decomp = true;
        else if (strcmp(argv[i], "-q") == 0 || strcmp(argv[i], "--quiet") == 0)
            quiet = true;
        else if ((strcmp(argv[i], "-n") == 0 || strcmp(argv[i], "--naming") == 0) && i+1 < argc) {
            i++;
            if      (strcmp(argv[i], "id")     == 0) naming = NAMING_ID;
            else if (strcmp(argv[i], "prefix") == 0) naming = NAMING_ID_PREFIX;
            else if (strcmp(argv[i], "dir")    == 0) naming = NAMING_ID_DIR;
            else {
                fprintf(stderr, "error: unknown naming mode '%s'\n", argv[i]);
                return 1;
            }
        }
        else if (!cpk_path)  cpk_path = argv[i];
        else if (!out_dir)   out_dir  = argv[i];
    }

    if (!cpk_path) { usage_extract(); return 1; }
    if (!out_dir)  out_dir = "output";

    CPK *cpk = cpk_new();
    if (!cpk) { fprintf(stderr, "error: out of memory\n"); return 1; }
    if (!cpk_read(cpk, argv[0])) { cpk_free(cpk); return 1; }

    Stream s = stream_open_read(cpk_path);
    s.little_endian = true;

    size_t total = 0, skipped = 0;

    for (size_t i = 0; i < cpk->file_table_len; i++) {
        const FileEntry *e = &cpk->file_table[i];
        if (e->file_type != FTYPE_FILE) continue;
        if (e->file_size == 0) { skipped++; continue; }

        char out_path[4096];
        build_out_path(out_path, sizeof(out_path), out_dir, e, naming);

        uint8_t *raw = stream_read_at(&s, (int64_t)e->file_offset, (size_t)e->file_size);
        if (!raw) {
            fprintf(stderr, "warn: read failed for %s (offset=0x%llx size=%llu)\n",
                    out_path,
                    (unsigned long long)e->file_offset,
                    (unsigned long long)e->file_size);
            skipped++;
            continue;
        }

        uint8_t *out_buf = raw;
        size_t   out_len = (size_t)e->file_size;

        if (!no_decomp &&
            e->extract_size > 0 && e->extract_size != e->file_size &&
            out_len >= 4 &&
            raw[0] == 'C' && raw[1] == 'R' && raw[2] == 'I' && raw[3] == 'L') {
            size_t dec_len = 0;
            uint8_t *dec = cpk_decompress(raw, (size_t)e->file_size,
                                          (size_t)e->extract_size, &dec_len);
            free(raw);
            if (!dec) {
                fprintf(stderr, "warn: decompression failed for %s\n", out_path);
                skipped++;
                continue;
            }
            out_buf = dec;
            out_len = dec_len;
        }

        if (!write_file(out_path, out_buf, out_len)) {
            free(out_buf);
            skipped++;
            continue;
        }

        if (!quiet)
            printf("extract: %s (%zu bytes)\n", out_path, out_len);

        free(out_buf);
        total++;
    }

    stream_close(&s);
    cpk_free(cpk);

    printf("done: %zu extracted, %zu skipped\n", total, skipped);
    return 0;
}

static int cmd_replace(int argc, char **argv) {
    if (argc < 3) { usage_replace(); return 1; }

    const char *cpk_path    = NULL;
    const char *target_name = NULL;
    const char *new_file    = NULL;
    bool        force       = false;

    for (int i = 0; i < argc; i++) {
        if (strcmp(argv[i], "--help") == 0 || strcmp(argv[i], "-h") == 0)
            { usage_replace(); return 0; }
        else if (strcmp(argv[i], "-f") == 0 || strcmp(argv[i], "--force") == 0)
            force = true;
        else if (!cpk_path)    cpk_path    = argv[i];
        else if (!target_name) target_name = argv[i];
        else if (!new_file)    new_file    = argv[i];
    }

    if (!cpk_path || !target_name || !new_file) { usage_replace(); return 1; }

    CPK *cpk = cpk_new();
    if (!cpk) { fprintf(stderr, "error: out of memory\n"); return 1; }
    if (!cpk_read(cpk, argv[0])) { cpk_free(cpk); return 1; }

    /* Match by: full path, filename only, or "ID%04d" / bare numeric string. */
    FileEntry *entry = NULL;
    for (size_t i = 0; i < cpk->file_table_len; i++) {
        FileEntry *e = &cpk->file_table[i];
        if (e->file_type != FTYPE_FILE) continue;

        char name[4096];
        build_entry_name(name, sizeof(name), e, NAMING_ID_PREFIX);

        if (strcmp(name, target_name) == 0) { entry = e; break; }

        /* Also try plain-id and dir modes as fallback. */
        char name_id[64], name_dir[128];
        build_entry_name(name_id,  sizeof(name_id),  e, NAMING_ID);
        build_entry_name(name_dir, sizeof(name_dir),  e, NAMING_ID_DIR);
        if (strcmp(name_id,  target_name) == 0) { entry = e; break; }
        if (strcmp(name_dir, target_name) == 0) { entry = e; break; }
    }

    if (!entry) {
        fprintf(stderr, "error: '%s' not found in archive\n", target_name);
        cpk_free(cpk);
        return 1;
    }

    FILE *nf = fopen(new_file, "rb");
    if (!nf) {
        fprintf(stderr, "error: cannot open %s: %s\n", new_file, strerror(errno));
        cpk_free(cpk);
        return 1;
    }
    fseeko(nf, 0, SEEK_END);
    size_t new_size = (size_t)ftello(nf);
    fseeko(nf, 0, SEEK_SET);

    uint8_t *new_buf = malloc(new_size ? new_size : 1);
    if (!new_buf) { fclose(nf); cpk_free(cpk); return 1; }
    if (fread(new_buf, 1, new_size, nf) != new_size) {
        fprintf(stderr, "error: read failed from %s\n", new_file);
        fclose(nf); free(new_buf); cpk_free(cpk); return 1;
    }
    fclose(nf);

    if (new_size > (size_t)entry->file_size && !force) {
        fprintf(stderr,
                "error: replacement (%zu bytes) exceeds original slot (%llu bytes)\n"
                "       use --force to allow (new file will be truncated in archive)\n",
                new_size, (unsigned long long)entry->file_size);
        free(new_buf);
        cpk_free(cpk);
        return 1;
    }

    /* Clamp to slot size if --force was given and file is larger. */
    size_t write_size = new_size < (size_t)entry->file_size
                      ? new_size
                      : (size_t)entry->file_size;

    entry->file_size    = (uint64_t)write_size;
    entry->extract_size = (uint64_t)write_size;
    cpk_update_entry(cpk, entry);

    FILE *fp = fopen(cpk_path, "r+b");
    if (!fp) {
        fprintf(stderr, "error: cannot open %s for writing: %s\n",
                cpk_path, strerror(errno));
        free(new_buf); cpk_free(cpk); return 1;
    }

    if (fseeko(fp, (off_t)entry->file_offset, SEEK_SET) != 0 ||
        fwrite(new_buf, 1, write_size, fp) != write_size) {
        fprintf(stderr, "error: write failed at 0x%llx\n",
                (unsigned long long)entry->file_offset);
        fclose(fp); free(new_buf); cpk_free(cpk); return 1;
    }

    /* Zero-pad the remaining slot space. */
    size_t pad = (size_t)entry->file_size - write_size;
    if (pad > 0) {
        uint8_t *z = calloc(pad, 1);
        if (z) { fwrite(z, 1, pad, fp); free(z); }
    }

    Stream out = { .fp = fp, .little_endian = false };
    if (cpk->cpk_packet)  cpk_write_cpk (cpk, &out);
    if (cpk->toc_packet)  cpk_write_toc (cpk, &out);
    if (cpk->etoc_packet) cpk_write_etoc(cpk, &out);
    if (cpk->itoc_packet) cpk_write_itoc(cpk, &out);
    if (cpk->gtoc_packet) cpk_write_gtoc(cpk, &out);

    fclose(fp);
    free(new_buf);

    printf("replaced: %s <- %s (%zu bytes written)\n",
           target_name, new_file, write_size);

    cpk_free(cpk);
    return 0;
}

static int cmd_info(int argc, char **argv) {
    if (argc < 1 || strcmp(argv[0], "--help") == 0) {
        fprintf(stderr, "usage: " TOOL_NAME " info <archive.cpk>\n");
        return argc < 1 ? 1 : 0;
    }

    CPK *cpk = cpk_new();
    if (!cpk) { fprintf(stderr, "error: out of memory\n"); return 1; }
    if (!cpk_read(cpk, argv[0])) { cpk_free(cpk); return 1; }

    size_t file_count = 0;
    for (size_t i = 0; i < cpk->file_table_len; i++)
        if (cpk->file_table[i].file_type == FTYPE_FILE) file_count++;

    printf("archive:        %s\n", argv[0]);
    printf("files:          %zu\n", file_count);
    printf("content_offset: 0x%llx\n", (unsigned long long)cpk->content_offset);

    printf("sections:      ");
    if (cpk->toc_offset  != OFFSET_INVALID) printf(" TOC(0x%llx)",  (unsigned long long)cpk->toc_offset);
    if (cpk->itoc_offset != OFFSET_INVALID) printf(" ITOC(0x%llx)", (unsigned long long)cpk->itoc_offset);
    if (cpk->etoc_offset != OFFSET_INVALID) printf(" ETOC(0x%llx)", (unsigned long long)cpk->etoc_offset);
    if (cpk->gtoc_offset != OFFSET_INVALID) printf(" GTOC(0x%llx)", (unsigned long long)cpk->gtoc_offset);
    printf("\n");

    printf("utf_encrypted:  %s\n", cpk->utf_encrypted ? "yes" : "no");

    cpk_free(cpk);
    return 0;
}


static void usage_build(void) {
    fprintf(stderr,
        "usage: " TOOL_NAME " build <src_dir> <output.cpk> [options]\n"
        "\n"
        "  -m, --mode MODE    toc   named files (mirrors directory layout)\n"
        "                     itoc  ID-only files (ID0001, 0001, etc.)\n"
        "                     auto  detect from filenames  [default]\n"
        "  -a, --align N      file slot alignment in bytes (default 2048)\n"
        "  -e, --encrypt      encrypt @UTF header packets\n"
        "  -v, --verbose      print each file as it is added\n"
    );
}

static int cmd_build(int argc, char **argv) {
    if (argc < 2) { usage_build(); return 1; }

    const char *src_dir  = NULL;
    const char *out_path = NULL;
    BuildOptions opts    = { BUILD_MODE_AUTO, 2048, false, false };

    for (int i = 0; i < argc; i++) {
        if (strcmp(argv[i], "--help") == 0 || strcmp(argv[i], "-h") == 0)
            { usage_build(); return 0; }
        else if (strcmp(argv[i], "-e") == 0 || strcmp(argv[i], "--encrypt") == 0)
            opts.encrypt = true;
        else if (strcmp(argv[i], "-v") == 0 || strcmp(argv[i], "--verbose") == 0)
            opts.verbose = true;
        else if ((strcmp(argv[i], "-a") == 0 || strcmp(argv[i], "--align") == 0) && i+1 < argc) {
            opts.align = (uint32_t)strtoul(argv[++i], NULL, 0);
            if (opts.align == 0) { fprintf(stderr, "error: invalid align value\n"); return 1; }
        }
        else if ((strcmp(argv[i], "-m") == 0 || strcmp(argv[i], "--mode") == 0) && i+1 < argc) {
            i++;
            if      (strcmp(argv[i], "toc")  == 0) opts.mode = BUILD_MODE_TOC;
            else if (strcmp(argv[i], "itoc") == 0) opts.mode = BUILD_MODE_ITOC;
            else if (strcmp(argv[i], "auto") == 0) opts.mode = BUILD_MODE_AUTO;
            else { fprintf(stderr, "error: unknown mode '%s'\n", argv[i]); return 1; }
        }
        else if (!src_dir)  src_dir  = argv[i];
        else if (!out_path) out_path = argv[i];
    }

    if (!src_dir || !out_path) { usage_build(); return 1; }
    return cpk_build(src_dir, out_path, &opts);
}

int main(int argc, char **argv) {
    if (argc < 2) { usage(); return 1; }

    const char *cmd = argv[1];
    int   sub_argc  = argc - 2;
    char **sub_argv = argv + 2;

    if (strcmp(cmd, "--help") == 0 || strcmp(cmd, "-h") == 0) { usage(); return 0; }
    if (strcmp(cmd, "--version") == 0 || strcmp(cmd, "-v") == 0) {
        printf(TOOL_NAME " " TOOL_VERSION "\n"); return 0;
    }

    if (strcmp(cmd, "list")    == 0) return cmd_list   (sub_argc, sub_argv);
    if (strcmp(cmd, "extract") == 0) return cmd_extract(sub_argc, sub_argv);
    if (strcmp(cmd, "replace") == 0) return cmd_replace(sub_argc, sub_argv);
    if (strcmp(cmd, "info")    == 0) return cmd_info   (sub_argc, sub_argv);
    if (strcmp(cmd, "build")   == 0) return cmd_build  (sub_argc, sub_argv);

    fprintf(stderr, "error: unknown command '%s'\n", cmd);
    usage();
    return 1;
}