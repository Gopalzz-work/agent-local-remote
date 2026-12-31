#ifndef ALR_CLI_LOG_H
#define ALR_CLI_LOG_H

/* The log of the operations on this Controller. main.c calls it for each command, so a command does
 * nothing for it.
 *
 * Each day (UTC) has one file: <state folder>/log/<date>.log. A line has five columns with a tab between
 * them: time, process number, Target or "-", command, and "started" or the exit code. The two lines of
 * one command have the same process number. A command with no second line was stopped from outside.
 * The log never has another argument, because it can have file contents or a password. */

#include <stdbool.h>
#include <stdint.h>

/* Writes the first line, and deletes the files that are too old. <target> can be NULL. */
bool alr_log_start(const char *folder, const char *command, const char *target);
bool alr_log_end(uint32_t code);

#endif
