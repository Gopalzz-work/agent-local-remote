#ifndef ALR_TARGET_COMMANDS_H
#define ALR_TARGET_COMMANDS_H

/* The normal commands ("alr run"). Each one has a holder (target/holder.h) from its start, so that it can
 * become a Job later: then no process and no output moves. If the Target Tool or the request ends before that,
 * the holder stops the command. This module knows nothing about the requests of the Controllers: see op_run.c. */

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#include "link/link.h"

enum alr_command_phase {
    ALR_COMMAND_FREE,
    ALR_COMMAND_SPARE, /* Only for this module: a holder that waits for a command. */
    ALR_COMMAND_STARTS,
    ALR_COMMAND_RUNS,
    /* The end. The caller has all output. */
    ALR_COMMAND_ENDED,  /* See alr_command_code. */
    ALR_COMMAND_JOB,    /* It is a Job now. See alr_command_number and alr_command_position. */
    ALR_COMMAND_FAILED, /* See alr_command_error. */
};

struct alr_command;

/* Gets the memory. False: there is none. */
bool alr_commands_open(void);
/* Moves data between this process and the holders. Returns true if something moved. */
bool alr_commands_step(void);
/* Starts a holder for the next command, if there is none. Call it when nothing else moves, because the start of a
 * process stops this process for some milliseconds. */
void alr_commands_prepare(void);

/* <request> is the content of ALR_HOLDER_RUN after the operation. NULL: there is no space, or it is too long.
 * <error> tells why. */
struct alr_command *alr_command_start(const uint8_t *request, size_t size, const char **error);
/* The caller does not need it now. A command that is not a Job stops. */
void alr_command_leave(struct alr_command *command);

enum alr_command_phase alr_command_phase(const struct alr_command *command);
/* While it runs: the input (channel 0, then the end) and the output (channels of common/run.h). Channel 0 of the
 * output is only for this module. NULL: it does not run. */
struct alr_stream *alr_command_stream(const struct alr_command *command);

/* The command becomes a Job, or it ends before that. Send no input after it. False: there is no place for a Job
 * now. */
bool alr_command_keep(struct alr_command *command);
/* True after alr_command_keep, until the holder could not do it. */
bool alr_command_keeps(const struct alr_command *command);

uint32_t alr_command_number(const struct alr_command *command);
/* The position in the output of the Job after all output that the caller got. */
uint64_t alr_command_position(const struct alr_command *command);
uint32_t alr_command_code(const struct alr_command *command);
const char *alr_command_error(const struct alr_command *command);

#endif
