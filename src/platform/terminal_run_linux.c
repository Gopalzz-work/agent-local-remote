#include "platform/terminal_run.h"

#include <assert.h>
#include <errno.h>
#include <fcntl.h>
#include <signal.h>
#include <stdlib.h>
#include <string.h>
#include <sys/prctl.h>
#include <sys/types.h>
#include <sys/wait.h>
#include <unistd.h>

#include "common/limits.h"
#include "platform/platform.h"

enum { PATHS_BYTES = 32768, PART_BYTES = 512, NOT_STARTED = 127 };

bool alr_terminal_finds(const char *program)
{
    static char paths[PATHS_BYTES];
    char path[ALR_MAX_PATH_BYTES];
    if (!alr_platform_environment("PATH", paths, sizeof paths)) {
        return false;
    }
    const char *folder = paths;
    while (folder != NULL) {
        const char *end = strchr(folder, ':');
        const size_t length = end == NULL ? strlen(folder) : (size_t)(end - folder);
        const int written = snprintf(path, sizeof path, "%.*s/%s", (int)length, folder, program);
        if (length > 0 && written > 0 && (size_t)written < sizeof path && access(path, X_OK) == 0) {
            return true;
        }
        folder = end == NULL ? NULL : end + 1;
    }
    return false;
}

/* The new process, until the program takes its place. */
static _Noreturn void start(const struct alr_terminal_run *run, int terminal, int errors)
{
    const int input = run->input == NULL ? terminal : fileno(run->input);
    if (prctl(PR_SET_PDEATHSIG, SIGTERM) == 0 && dup2(input, STDIN_FILENO) != -1 &&
        dup2(terminal, STDOUT_FILENO) != -1 && dup2(errors, STDERR_FILENO) != -1) {
        /* execvp does not change the texts. POSIX declares the parameter without const for old programs. */
        (void)execvp(run->arguments[0], (char *const *)(void *)run->arguments);
    }
    _exit(NOT_STARTED);
}

static void show(int terminal, const char *part, size_t size)
{
    size_t done = 0;
    while (done < size) {
        const ssize_t written = write(terminal, part + done, size - done);
        if (written < 0 && errno != EINTR) {
            return; /* The terminal closed. The program finds it too. */
        }
        done += written > 0 ? (size_t)written : 0;
    }
}

/* Reads to the end of stderr. */
static void read_errors(const struct alr_terminal_run *run, int terminal, int errors)
{
    char part[PART_BYTES];
    ssize_t size = 0;
    do {
        size = read(errors, part, sizeof part);
        if (size > 0) {
            show(terminal, part, (size_t)size);
            alr_terminal_keep_line(run, part, (size_t)size);
        }
    } while (size > 0 || (size == -1 && errno == EINTR));
}

static bool run_in(const struct alr_terminal_run *run, int terminal, int *code)
{
    int errors[2];
    int status = 0;
    if ((run->input != NULL && lseek(fileno(run->input), 0, SEEK_SET) != 0) || pipe2(errors, O_CLOEXEC) != 0) {
        return false;
    }
    const pid_t child = fork();
    if (child == 0) {
        start(run, terminal, errors[1]);
    }
    (void)close(errors[1]); /* Only the program writes there. */
    if (child != -1) {
        read_errors(run, terminal, errors[0]);
    }
    (void)close(errors[0]); /* It was only for reading. */
    if (child == -1) {
        return false;
    }
    pid_t done = waitpid(child, &status, 0);
    while (done == -1 && errno == EINTR) {
        done = waitpid(child, &status, 0);
    }
    *code = done == child && WIFEXITED(status) ? WEXITSTATUS(status) : EXIT_FAILURE;
    return *code != NOT_STARTED;
}

bool alr_terminal_run(const struct alr_terminal_run *run, int *code)
{
    assert(run != NULL && run->arguments[0] != NULL && run->last_error_size > 2 && code != NULL);
    run->last_error[0] = '\0';
    char test[4];
    /* A test has no terminal. See terminal.h. */
    const bool is_test =
        alr_platform_environment("ALR_TEST_PASSWORD_INPUT", test, sizeof test) && strcmp(test, "1") == 0;
    const int terminal = open(is_test ? "/dev/null" : "/dev/tty", O_RDWR | O_CLOEXEC);
    if (terminal == -1) {
        return false;
    }
    const bool started = run_in(run, terminal, code);
    (void)close(terminal); /* The person already saw all text. */
    return started;
}
