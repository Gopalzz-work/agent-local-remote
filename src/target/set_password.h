#ifndef ALR_TARGET_SET_PASSWORD_H
#define ALR_TARGET_SET_PASSWORD_H

/* Asks a person for a new Tools Password and saves it. It also ends the guess delay. A Target Tool that
 * runs uses the new password immediately. Returns the exit code of the program. */
int alr_set_password(const char *folder);

#endif
