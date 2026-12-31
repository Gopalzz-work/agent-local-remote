#ifndef ALR_COMMON_PROGRAM_H
#define ALR_COMMON_PROGRAM_H

/* What the three programs have in common. */

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#include "platform/platform.h"

enum {
    /* The exit code for each error of alr itself, also for wrong arguments. A remote command can return
     * this code too. Then the last line on stderr tells the difference: see cli/cmd_run.c. */
    ALR_EXIT_ERROR = 255,
    /* Not an exit code. A CLI command returns it to main.c, which prints the usage of the command. */
    ALR_EXIT_USAGE = 2
};

/* These functions return the exit code of the program. */
int alr_program_version(const char *name);
int alr_program_usage(const char *text);
/* Prints "error: <text>". */
int alr_program_error(const char *text);

/* From now on, the two functions above keep their text, so that the CLI can print it after the output. */
void alr_program_hold_errors(void);
/* The kept text, or "". */
const char *alr_program_held_errors(void);

/* True if the only argument is --version. */
bool alr_program_wants_version(const struct alr_arguments *arguments);

/* The state folder of the Controller: ALR_STATE_DIR, or a folder of this user account. */
bool alr_state_folder(char *path, size_t size);

/* Reads a decimal number with no other characters. */
bool alr_parse_number(const char *text, uint32_t minimum, uint32_t maximum, uint32_t *number);

#endif
