#ifndef ALR_BROKER_LOGIN_H
#define ALR_BROKER_LOGIN_H

/* The program that asks the person for the Tools Password. "alr connect" starts it in its own window. It
 * makes its own connection, so the password never goes to another process. After a correct login, each side
 * has the key of the other side in its list, and the Broker can connect. */

#include <stdbool.h>

/* <window> is true if the window closes at the end of the program. <different> is true if another PC had this
 * address before. Returns the exit code of the program. */
int alr_login_run(const char *folder, const char *target, bool window, bool different);

#endif
