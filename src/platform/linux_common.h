#ifndef ALR_PLATFORM_LINUX_COMMON_H
#define ALR_PLATFORM_LINUX_COMMON_H

/* Only for the Linux files of this folder. */

#include <stdbool.h>

#include "platform/disk.h"
#include "platform/io.h"

/* A stream on one end of a pipe, or on a file. It takes the descriptor in each case. NULL if all streams
 * are in use. A descriptor that can block must be for reading only. */
struct alr_io *alr_linux_stream(int descriptor);

/* process_linux.c: frees the closed processes that ended. alr_io_wait calls it after SIGCHLD, so that no
 * ended process stays in the process list. */
void alr_linux_collect(void);

/* disk_linux.c */
enum alr_disk_status alr_linux_disk_reason(int error);
/* Makes each folder above the file. */
enum alr_disk_status alr_linux_create_folders(const char *path);

#endif
