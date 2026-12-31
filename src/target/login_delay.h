#ifndef ALR_TARGET_LOGIN_DELAY_H
#define ALR_TARGET_LOGIN_DELAY_H

/* The guess delay. After each ALR_MAX_WRONG_PASSWORDS wrong passwords, the Target refuses all logins for
 * some time, and each time is two times longer. A Controller with a known key does not log in, so the
 * delay never affects it.
 *
 * The number of wrong passwords is in a file. After a restart, a delay that did not end starts again with
 * its full time. So no restart makes it shorter, and a wrong clock has no effect. */

#include <stdbool.h>
#include <stdint.h>

/* The time in seconds until a login is possible. 0: it is possible now. Returns false if the file cannot be
 * used. Then no login is permitted. Call it also at the start of the program, because the time starts with
 * the first call. */
bool alr_login_delay(const char *folder, uint64_t now, uint32_t *seconds);

/* Counts one wrong password. Call it before the check of the password, so that nobody can stop the count.
 * Returns false if the file cannot be written. Then the caller must not check the password. */
bool alr_login_delay_count(const char *folder, uint64_t now);

/* After a correct password, or after a new Tools Password. */
bool alr_login_delay_clear(const char *folder);

#endif
