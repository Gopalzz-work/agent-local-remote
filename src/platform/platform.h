#ifndef ALR_PLATFORM_PLATFORM_H
#define ALR_PLATFORM_PLATFORM_H

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

/* The arguments of the program as UTF-8. values[0] is the program. */
struct alr_arguments {
    int count;
    const char *const *values;
};

/* Prepares the process. Call it first in each program.
 * After success, stdout and stderr write the same bytes on each system. */
bool alr_platform_start(int argc, char *const argv[], struct alr_arguments *arguments);

/* A clock that only goes forward. */
uint64_t alr_platform_now_ms(void);
void alr_platform_sleep_ms(uint32_t time);

/* Gives an empty text if the variable does not exist. Returns false if <value> is too small. */
bool alr_platform_environment(const char *name, char *value, size_t size);

/* The path of this program, for alr_process_start. */
bool alr_platform_own_program(char *path, size_t size);
/* The full path of the current folder. */
bool alr_platform_current_folder(char *path, size_t size);

/* The program Bun, from PATH or from its normal folder. Returns false if it is not there. It never looks in the
 * current folder, which can have a file of somebody else. */
bool alr_platform_find_bun(char *path, size_t size);

uint32_t alr_platform_process_id(void);

/* The name of this PC. Returns false if <name> is too small. */
bool alr_platform_computer_name(char *name, size_t size);

/* The default folder for the settings of this user account. */
bool alr_platform_user_folder(char *path, size_t size);

/* Starts a program from the folder of this program with one argument. It has no console and no
 * open file of this process, and it continues when this process ends. */
bool alr_platform_start_background(const char *program, const char *argument);

/* From now on, stderr writes to this file. An old file is replaced. */
bool alr_platform_errors_to_file(const char *path);

#endif
