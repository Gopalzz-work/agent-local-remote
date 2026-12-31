#ifndef ALR_TARGET_LOGINS_H
#define ALR_TARGET_LOGINS_H

/* The logins with the Tools Password on the Target. A correct login only adds the key of the Controller
 * to the list. After that, the Controller makes a normal connection with its key. */

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#include "common/limits.h"
#include "link/secure.h"

/* Each connection of the server has its own place. */
#define ALR_LOGIN_PLACES (ALR_MAX_CONTROLLERS + ALR_MAX_GUESTS)

/* <folder> stays in use. A delay from before the start of the program starts again. */
bool alr_logins_start(const char *folder, uint64_t now);

/* The connection is in the phase CHECK_KEY and asks for a login. */
void alr_logins_open(size_t place, struct alr_secure *secure);
/* Returns true if something changed. */
bool alr_logins_step(size_t place, struct alr_secure *secure, uint64_t now);
/* Clears the data of the login. It works also for a place with no login. */
void alr_logins_close(size_t place);

#endif
