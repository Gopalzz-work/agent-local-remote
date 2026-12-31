#ifndef ALR_CLI_RUN_ARGUMENTS_H
#define ALR_CLI_RUN_ARGUMENTS_H

/* The command line of a remote command. "alr run" and "alr job start" have the same one. */

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#include "common/limits.h"
#include "platform/platform.h"

/* The options for the Target Tool, in the format of common/run.h. */
struct alr_run_fields {
    size_t used;
    bool full;
    uint8_t data[ALR_BLOCK_BYTES];
};

/* Reads the options, then the command or --exec and its arguments. The first argument is the Target.
 * <input> is true after --stdin. If it is NULL, this option does not exist. False: they are wrong. */
bool alr_run_arguments(const struct alr_arguments *arguments, struct alr_run_fields *fields, bool *input);

#endif
