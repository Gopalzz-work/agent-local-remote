#ifndef ALR_TARGET_CHECK_H
#define ALR_TARGET_CHECK_H

#include "target/server.h"

/* The short test after a setup: connects to the Target Tool on this PC and compares its key with the key in
 * the state folder. Without an address, it uses 127.0.0.1. Returns the exit code of the program. */
int alr_check(const struct alr_server_options *options);
/* The same test for a Target Tool that uses these options. Returns NULL, or the problem. */
const char *alr_check_answer(const struct alr_server_options *options);

#endif
