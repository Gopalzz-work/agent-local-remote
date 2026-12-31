#ifndef ALR_TARGET_SYSTEM_HELPER_H
#define ALR_TARGET_SYSTEM_HELPER_H

/* alr-target starts itself a second time as a helper for system data, processes and services. The helper
 * can wait for a slow service or disk, and the Target Tool continues with its other requests. A cancel
 * stops the helper.
 *
 *   alr-target system <process of the Target Tool> info | processes | services
 *   alr-target system <process of the Target Tool> stop-process <number>
 *   alr-target system <process of the Target Tool> start | stop | restart <service>
 *
 * It writes the text of common/system.h to stdout. After an error, it writes the reason to stderr and the
 * exit code is not 0. */

#include "platform/platform.h"

#define ALR_HELPER_WORD "system"

int alr_system_helper(const struct alr_arguments *arguments);

#endif
