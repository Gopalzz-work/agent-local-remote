#ifndef ALR_BROKER_NEW_PASSWORD_H
#define ALR_BROKER_NEW_PASSWORD_H

#include <stdbool.h>

/* Asks the person for a new Tools Password of a Target and changes it. The Controller must have access. The
 * password stays in this process: the Target gets only the values that check it. <window>: the terminal closes at
 * the end, so the person must be able to read an error first. Returns the exit code of the program. */
int alr_new_password_run(const char *target, bool window);

#endif
