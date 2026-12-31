#ifndef ALR_TARGET_RUN_OPTIONS_H
#define ALR_TARGET_RUN_OPTIONS_H

/* Reads the fields of common/run.h. */

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#include "common/limits.h"
#include "platform/process.h"

/* The options of one start, as texts with a null character. */
struct alr_run_options {
    char text[ALR_BLOCK_BYTES];
    size_t used;
    const char *arguments[ALR_MAX_ARGUMENTS + 1];
    size_t argument_count;
    const char *environment[ALR_MAX_ARGUMENTS + 1];
    size_t environment_count;
    struct alr_process_options process;
    uint32_t limit_seconds;  /* 0: there is no such field. */
    const char *controller;  /* NULL: there is no such field. */
};

/* Returns false if the fields are wrong. The texts are in <options>. */
bool alr_run_options_read(struct alr_run_options *options, const uint8_t *data, size_t size);

#endif
