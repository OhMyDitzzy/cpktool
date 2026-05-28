#ifndef CPKTOOL_BUILD_H
#define CPKTOOL_BUILD_H

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

/*
 * CPK archive builder.
 *
 * Reads a directory tree produced by `cpktool extract` and writes a new
 * CPK file from scratch.  Does not depend on any pre-existing CPK; the
 * only shared code is cpk.h (for the crypt/patch helpers) and
 * utf_write.h (for @UTF serialization).
 *
 * Two layout modes are supported:
 *
 *   TOC   — files have real directory/filename pairs (classic name-based CPK).
 *            Source directory layout is mirrored as-is.
 *
 *   ITOC  — files are addressed by numeric ID only.
 *            Filenames must be parseable as "ID<N>", "<N>", or "ID<N>/<N>".
 *            Files with size <= 65535 go into DataL (u16 fields);
 *            larger files go into DataH (u32 fields).
 *
 * Auto-detect picks ITOC when every file in the source directory matches
 * the numeric-ID pattern, TOC otherwise.
 */

typedef enum {
    BUILD_MODE_AUTO = 0,
    BUILD_MODE_TOC,
    BUILD_MODE_ITOC,
} BuildMode;

typedef struct {
    BuildMode mode;
    uint32_t align; /* file slot alignment in bytes (default 2048) */
    bool encrypt;   /* encrypt @UTF packets (default false) */
    bool verbose;   /* print per-file progress */
} BuildOptions;

/* Build a CPK archive.
   src_dir  — directory produced by `cpktool extract`
   out_path — path of the CPK file to create (overwritten if it exists)
   Returns 0 on success, non-zero on failure. */
int cpk_build(const char *src_dir, const char *out_path, const BuildOptions *opts);

#endif /* CPKTOOL_BUILD_H */
