#include "target/set_password.h"

#include <assert.h>
#include <stdio.h>
#include <stdlib.h>

#include "access/password.h"
#include "common/program.h"
#include "platform/terminal.h"
#include "target/login_delay.h"
#include "tls/tls.h"

int alr_set_password(const char *folder)
{
    assert(folder != NULL);
    char password[ALR_PASSWORD_TEXT_BYTES] = "";
    if (!alr_terminal_open()) {
        return alr_program_error("A person must run this command in a terminal.");
    }
    const char *problem = alr_password_ask_new(password);
    if (problem == NULL && !(alr_password_save(folder, password) && alr_login_delay_clear(folder))) {
        problem = "The state folder cannot be used.";
    }
    alr_tls_clear(password, sizeof password);
    alr_terminal_close();
    if (problem != NULL) {
        return alr_program_error(problem);
    }
    return printf("The Tools Password is set.\n") > 0 && fflush(stdout) == 0 ? EXIT_SUCCESS : ALR_EXIT_ERROR;
}
