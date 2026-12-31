#ifndef ALR_TARGET_PATTERN_H
#define ALR_TARGET_PATTERN_H

/* Patterns for file names. common/found.h has the rules. */

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#include "common/limits.h"

/* A pattern with braces becomes a list of patterns without braces. */
struct alr_pattern {
    size_t count;
    char texts[ALR_MAX_PATTERNS][ALR_MAX_PATTERN_BYTES];
};

/* Returns NULL, or the text of the error. */
const char *alr_pattern_parse(struct alr_pattern *pattern, const uint8_t *data, size_t size);

/* <path> has "/" between the names. */
bool alr_pattern_matches(const struct alr_pattern *pattern, const char *path);

#endif
