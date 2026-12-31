#ifndef ALR_TARGET_CHECK_H
#define ALR_TARGET_CHECK_H

#include "target/server.h"

/* The short test after a setup: connects to the Target Tool on this PC and compares its key with the key in
 * the state folder. The address has no effect. Returns the exit code of the program. */
int alr_check(const struct alr_server_options *options);

#endif
