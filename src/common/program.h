#ifndef ALR_COMMON_PROGRAM_H
#define ALR_COMMON_PROGRAM_H

/* What the three programs have in common. */

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#include "platform/platform.h"

/* Provisional values. The issue about remote commands selects the final ones. */
enum { ALR_EXIT_ERROR = 1, ALR_EXIT_USAGE = 2 };

/* These functions return the exit code of the program. */
int alr_program_version(const char *name);
int alr_program_usage(const char *text);
/* Prints "error: <text>". */
int alr_program_error(const char *text);

/* True if the only argument is --version. */
bool alr_program_wants_version(const struct alr_arguments *arguments);

/* The state folder of the Controller: ALR_STATE_DIR, or a folder of this user account. */
bool alr_state_folder(char *path, size_t size);

/* Reads a decimal number with no other characters. */
bool alr_parse_number(const char *text, uint32_t minimum, uint32_t maximum, uint32_t *number);

#endif
