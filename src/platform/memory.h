#ifndef ALR_PLATFORM_MEMORY_H
#define ALR_PLATFORM_MEMORY_H

/* Large fixed arrays of one role of a program. alr-target is also the holder and the launcher of each command.
 * Windows reserves memory for each static array in each of these processes, so a large array that only one of
 * them needs comes from here. Call it only at the start of a process. The memory stays until its end. */

#include <stddef.h>

/* The memory starts with zeros. NULL: the system has no space. */
void *alr_start_memory(size_t count, size_t size);

#endif
