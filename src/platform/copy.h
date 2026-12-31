#ifndef ALR_PLATFORM_COPY_H
#define ALR_PLATFORM_COPY_H

/* Copies program files, for example to a USB drive. In contrast to platform/files.h, the new files and
 * folders have the normal rights of their place. */

#include <stdbool.h>
#include <stddef.h>

#include "platform/files.h"

/* The path of a file or folder beside this program. */
bool alr_copy_source(const char *name, char *path, size_t size);

bool alr_copy_exists(const char *path);

/* Makes the folder and the folders above it. An existing folder is correct too. */
bool alr_copy_folder(const char *path);

/* Replaces the full file in one step. On Linux each user can read and start the new file. MISSING: there
 * is no file <from>. */
enum alr_file_status alr_copy_file(const char *from, const char *to);

#endif
