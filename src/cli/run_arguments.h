#ifndef ALR_CLI_RUN_ARGUMENTS_H
#define ALR_CLI_RUN_ARGUMENTS_H

/* The command line of a remote command. "alr run" and "alr job start" have the same one. */

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#include "common/limits.h"
#include "common/run.h"
#include "platform/platform.h"

/* The options for the Target Tool, in the format of common/run.h. */
struct alr_run_fields {
    size_t used;
    bool full;
    uint8_t data[ALR_BLOCK_BYTES];
};

/* Adds one field. If there is no space, <full> becomes true. */
void alr_run_put(struct alr_run_fields *fields, enum alr_run_tag tag, const char *value);

/* Reads the options, then the command or --exec and its arguments. The first argument is the Target.
 * <input> is true after --stdin. If it is NULL, --stdin and --limit do not exist. False: they are wrong. */
bool alr_run_arguments(const struct alr_arguments *arguments, struct alr_run_fields *fields, bool *input);

#endif
