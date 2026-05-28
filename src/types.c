#include "types.h"

#include <stdlib.h>
#include <string.h>

/* Duplicate a string, returning NULL safely when src is NULL. */
char *xstrdup(const char *src) {
    if (!src)
        return NULL;
    size_t len = strlen(src) + 1;
    char *dst  = malloc(len);
    if (dst)
        memcpy(dst, src, len);
    return dst;
}
