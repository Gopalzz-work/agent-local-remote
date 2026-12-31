#include "platform/uninstall.h"

#include <errno.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/types.h>
#include <sys/wait.h>
#include <unistd.h>

#include "common/limits.h"
#include "platform/copy.h"

#define INSTALLED_STATE "/var/lib/alr"

enum { SCRIPT_BYTES = 64 };

/* The script stops the service of this process. So systemd starts it as a separate service. Its messages are
 * in the journal: journalctl -u alr-remove. */
static _Noreturn void start(const char *script)
{
    char commands[SCRIPT_BYTES];
    /* A text that is too long is cut. */
    (void)snprintf(commands, sizeof commands, "sleep %u; exec /bin/sh \"$0\" --remove",
                   ALR_UNINSTALL_DELAY_SECONDS); /* The text always fits. */
    (void)execlp("systemd-run", "systemd-run", "--quiet", "--collect", "--no-block", "--unit=alr-remove", "/bin/sh",
                 "-c", commands, script, (char *)NULL); /* It returns only after an error. */
    _exit(EXIT_FAILURE);
}

enum alr_uninstall_status alr_uninstall_start(const char *state_folder)
{
    char script[ALR_MAX_PATH_BYTES];
    if (strcmp(state_folder, INSTALLED_STATE) != 0 || !alr_copy_source("setup.sh", script, sizeof script) ||
        !alr_copy_exists(script)) {
        return ALR_UNINSTALL_NOT_INSTALLED;
    }
    const pid_t child = fork();
    if (child == -1) {
        return ALR_UNINSTALL_FAILED;
    }
    if (child == 0) {
        start(script);
    }
    int status = 0;
    pid_t done = waitpid(child, &status, 0);
    while (done == -1 && errno == EINTR) {
        done = waitpid(child, &status, 0);
    }
    return done == child && WIFEXITED(status) && WEXITSTATUS(status) == EXIT_SUCCESS ? ALR_UNINSTALL_STARTED
                                                                                     : ALR_UNINSTALL_FAILED;
}
