#ifndef ALR_PLATFORM_PLATFORM_H
#define ALR_PLATFORM_PLATFORM_H

#include <stdbool.h>

/* Prepares the process. Call it first in each program.
 * After success, stdout and stderr write the same bytes on each system. */
bool alr_platform_start(void);

#endif
