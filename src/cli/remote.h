#ifndef ALR_CLI_REMOTE_H
#define ALR_CLI_REMOTE_H

/* What "alr run" and "alr job" have in common: the options of a command, its output, its exit code. */

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#include "common/limits.h"
#include "link/link.h"
#include "platform/platform.h"

/* The options for the Target Tool, in the format of common/run.h. */
struct alr_remote_fields {
    size_t used;
    bool full;
    uint8_t data[ALR_BLOCK_BYTES];
};

struct alr_remote_output {
    bool failed;    /* A write was not possible. */
    bool line_open; /* The last output did not end with a line end. */
};

/* Reads the options, then the command or --exec and its arguments. <first> is the index of the first one
 * of them. <input> is true after --stdin. NULL: this option does not exist. False: they are wrong. */
bool alr_remote_command(const struct alr_arguments *arguments, int first, struct alr_remote_fields *fields,
                        bool *input);

/* Writes the data to stdout, or to stderr for the channel of stderr. */
void alr_remote_print(struct alr_remote_output *output, const struct alr_chunk *chunk);
/* A message of alr after the output of the command must be on its own line. */
void alr_remote_start_line(struct alr_remote_output *output);
/* The exit code of this program for the exit code of a command. Call it after all output and all other
 * messages, because the message for a large code must be the last line. */
int alr_remote_exit_code(struct alr_remote_output *output, uint32_t code);

#endif
