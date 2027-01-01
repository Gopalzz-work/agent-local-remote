#ifndef ALR_PLATFORM_ACCOUNT_H
#define ALR_PLATFORM_ACCOUNT_H

/* An installed Target Tool runs with the rights of the system. Each command must run in the account of the
 * person who did the setup. */

#include <stdbool.h>
#include <stddef.h>

/* From now on, alr_process_start starts each command in this account. Programs that this process starts get
 * the setting too, in the environment variable ALR_ACCOUNT. On Windows, <account> is a SID such as
 * S-1-5-21-1-2-3-1001. On Linux it is a user name. Returns false if it is not a correct account. */
bool alr_account_select(const char *account);

/* For the process that works with the files of the person. Call it first. On Windows, this process loses each privilege
 * that passes the access rights of a file. Its new files belong to the person, or to the group of the administrators if
 * the process has administrator rights. On Linux, the change of the user did all of this. False: do not continue. */
bool alr_account_limit(void);

/* For the same process, before it opens a path. If it has administrator rights on Windows, the system then refuses each
 * link that a program without these rights made (ALR_DISK_UNTRUSTED_LINK). In each other case nothing changes. False: this
 * version of Windows cannot do it. */
bool alr_account_refuse_links(void);

#endif
