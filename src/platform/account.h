#ifndef ALR_PLATFORM_ACCOUNT_H
#define ALR_PLATFORM_ACCOUNT_H

/* An installed Target Tool runs with the rights of the system. Each command must run in the account of the
 * person who did the setup. */

#include <stdbool.h>

/* From now on, alr_process_start starts each command in this account. Programs that this process starts get
 * the setting too, in the environment variable ALR_ACCOUNT. On Windows, <account> is a SID such as
 * S-1-5-21-1-2-3-1001. On Linux it is a user name. Returns false if it is not a correct account. */
bool alr_account_select(const char *account);

#endif
