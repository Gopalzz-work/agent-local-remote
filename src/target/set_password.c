#include "target/set_password.h"

#include <assert.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "access/password.h"
#include "common/program.h"
#include "platform/terminal.h"
#include "target/login_delay.h"
#include "tls/tls.h"

/* One more character shows that a text is too long. */
enum { PASSWORD_BYTES = ALR_MAX_PASSWORD_CHARS + 2 };

/* Returns NULL, or the problem. */
static const char *set(const char *folder, char *first, char *second)
{
    if (!alr_terminal_ask("New Tools Password (12 characters or more): ", first, PASSWORD_BYTES)) {
        return "No password was typed.";
    }
    const char *problem = alr_password_problem(first);
    if (problem != NULL) {
        return problem;
    }
    if (!alr_terminal_ask("The same password again: ", second, PASSWORD_BYTES) ||
        strlen(first) != strlen(second) || !alr_same_secret(first, second, strlen(first))) {
        return "The two passwords are different.";
    }
    return alr_password_save(folder, first) && alr_login_delay_clear(folder)
               ? NULL
               : "The state folder cannot be used.";
}

int alr_set_password(const char *folder)
{
    assert(folder != NULL);
    char first[PASSWORD_BYTES] = "";
    char second[PASSWORD_BYTES] = "";
    if (!alr_terminal_open()) {
        return alr_program_error("A person must run this command in a terminal.");
    }
    const char *problem = set(folder, first, second);
    alr_tls_clear(first, sizeof first);
    alr_tls_clear(second, sizeof second);
    alr_terminal_close();
    if (problem != NULL) {
        return alr_program_error(problem);
    }
    return printf("The Tools Password is set.\n") > 0 && fflush(stdout) == 0 ? EXIT_SUCCESS : ALR_EXIT_ERROR;
}
