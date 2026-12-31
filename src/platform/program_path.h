#ifndef ALR_PLATFORM_PROGRAM_PATH_H
#define ALR_PLATFORM_PROGRAM_PATH_H

/* Only for the Linux files of this folder. */

#include <stdbool.h>
#include <stddef.h>

/* The path of a program in the folder of this program. */
bool alr_program_path(const char *program, char *path, size_t size);

#endif
