#ifndef ALR_PLATFORM_LINUX_COMMON_H
#define ALR_PLATFORM_LINUX_COMMON_H

/* Only for the Linux files of this folder. */

#include <stdbool.h>
#include <stddef.h>

#include "platform/io.h"

/* A stream on one end of a pipe, or on a file. It takes the descriptor in each case. NULL if all streams
 * are in use. A descriptor that can block must be for reading only. */
struct alr_io *alr_linux_stream(int descriptor);

/* Writes everything to a descriptor that can block. False: errno has the reason. */
bool alr_linux_write_all(int descriptor, const void *data, size_t size);

/* process_linux.c: frees the closed processes that ended. alr_io_wait calls it after SIGCHLD, so that no
 * ended process stays in the process list. */
void alr_linux_collect(void);

#endif
