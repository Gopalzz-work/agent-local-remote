#ifndef ALR_PLATFORM_ACCOUNT_LINUX_H
#define ALR_PLATFORM_ACCOUNT_LINUX_H

/* Only for the Linux files of this folder: the user account that a command runs as. platform/account.h
 * selects it with its name. */

#include <stdbool.h>
#include <sys/types.h>

#include "common/limits.h"
#include "platform/account.h"

#define ALR_ACCOUNT "ALR_ACCOUNT"

enum { ALR_ACCOUNT_VARIABLES = 6, ALR_ACCOUNT_VARIABLE_BYTES = ALR_MAX_PATH_BYTES + 64 };

struct alr_account {
    /* The account of this process, with its environment. The other fields have no value. */
    bool own;
    uid_t user;
    gid_t group;
    char name[ALR_MAX_PATH_BYTES];
    /* The shell that loads the login settings. */
    char shell[ALR_MAX_PATH_BYTES];
    char text[ALR_ACCOUNT_VARIABLES][ALR_ACCOUNT_VARIABLE_BYTES];
    /* NAME=VALUE. NULL is after the last one. */
    const char *variables[ALR_ACCOUNT_VARIABLES + 1];
};

/* Returns NULL, or the problem. <root>: root, and not the person. */
const char *alr_account_find(bool root, struct alr_account *account);

/* This process gets the rights of the account, and can never go back. */
bool alr_account_become(const struct alr_account *account);

/* The text for the login shell: it starts the program in its arguments. */
const char *alr_account_script(const struct alr_account *account);

#endif
