#ifndef ALR_PLATFORM_WINDOWS_ACCOUNT_H
#define ALR_PLATFORM_WINDOWS_ACCOUNT_H

/* Only for the Windows files of this folder. */

#include "platform/windows_common.h"

struct alr_windows_account {
    HANDLE token;     /* NULL: commands run in the account of this process. */
    HANDLE profile;   /* NULL: the system already has the profile of the person in use. */
    wchar_t *desktop; /* For STARTUPINFO. */
};

/* Finds the account of alr_account_select. If its person is logged in, the token is for that session.
 * If not, it is for a logon in the background. An administrator gets the elevated token. After an error,
 * <problem> has a text and the result is false. Close the account in each case. */
bool alr_windows_account_open(struct alr_windows_account *account, char *problem, size_t size);
void alr_windows_account_close(struct alr_windows_account *account);

/* The variables of the account. NULL after an error. */
wchar_t *alr_windows_account_environment(const struct alr_windows_account *account);
void alr_windows_account_environment_free(const struct alr_windows_account *account, wchar_t *block);
/* The home folder of the account. */
bool alr_windows_account_home(const struct alr_windows_account *account, char *home, size_t size);

#endif
