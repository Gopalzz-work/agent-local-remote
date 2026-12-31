#ifndef ALR_TARGET_UPDATE_RUN_H
#define ALR_TARGET_UPDATE_RUN_H

/* The change to a new version. The old Target Tool closed all its connections and its port. Then it puts the
 * new file in place, starts it as a second process, and checks that it answers. If it does not, the old file
 * comes back. The old process stays as the parent until the service or the PC restarts, so the service manager
 * sees no change.
 *
 * The next update has no third process: the Target Tool then ends with ALR_EXIT_UPDATE, and the parent does the
 * change. So the exit code, the option --parent, the first line of "alr-target run" and the name of the new file
 * can never change. */

#include <stdbool.h>
#include <stdint.h>

#include "target/server.h"

enum { ALR_EXIT_UPDATE = 75 };

/* Returns the exit code of the program when the new Target Tool ends. */
int alr_update_run(const struct alr_server_options *options);

/* True if the program with this hash did not start here before. */
bool alr_update_failed_before(const char *folder, const uint8_t *hash);

#endif
