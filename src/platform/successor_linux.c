#include "platform/successor.h"

#include <assert.h>
#include <errno.h>
#include <fcntl.h>
#include <signal.h>
#include <stdlib.h>
#include <sys/prctl.h>
#include <sys/syscall.h>
#include <sys/types.h>
#include <sys/wait.h>
#include <unistd.h>

#include "platform/platform.h"

enum { MAX_ARGUMENTS = 16, WAIT_MS = 10, SIGNAL_CODE = 128 };

static _Noreturn void run(const char *program, const char *const *arguments, pid_t parent, int output)
{
    const char *values[MAX_ARGUMENTS + 2] = {program};
    sigset_t none;
    for (size_t i = 0; i < MAX_ARGUMENTS && arguments[i] != NULL; i++) {
        values[i + 1] = arguments[i];
    }
    const int input = open("/dev/null", O_RDONLY | O_CLOEXEC);
    if (prctl(PR_SET_PDEATHSIG, SIGKILL) == 0 && getppid() == parent && input != -1 &&
        dup2(input, STDIN_FILENO) != -1 && dup2(output, STDOUT_FILENO) != -1 && signal(SIGPIPE, SIG_DFL) != SIG_ERR &&
        signal(SIGCHLD, SIG_DFL) != SIG_ERR && sigemptyset(&none) == 0 && pthread_sigmask(SIG_SETMASK, &none, NULL) == 0 &&
        syscall(SYS_close_range, STDERR_FILENO + 1, ~0U, 0U) == 0) { /* musl has no function for it. */
        (void)execv(program, (char *const *)values); /* It returns only after an error. */
    }
    _exit(EXIT_FAILURE);
}

bool alr_successor_start(struct alr_successor *successor, const char *program, const char *const *arguments)
{
    int ends[2] = {-1, -1};
    *successor = (struct alr_successor){.descriptor = -1};
    if (pipe2(ends, O_CLOEXEC) != 0) {
        return false;
    }
    const pid_t parent = getpid();
    const bool ready = fcntl(ends[0], F_SETFL, O_NONBLOCK) == 0;
    const pid_t child = ready ? fork() : -1;
    if (child == 0) {
        run(program, arguments, parent, ends[1]);
    }
    (void)close(ends[1]); /* The new process has a copy. */
    successor->id = child;
    successor->descriptor = ends[0];
    successor->running = child != -1;
    if (child == -1) {
        (void)close(ends[0]); /* It was never in use. */
        successor->descriptor = -1;
    }
    return child != -1;
}

size_t alr_successor_read(struct alr_successor *successor, char *data, size_t size)
{
    const ssize_t done = successor->descriptor == -1 ? 0 : read(successor->descriptor, data, size);
    return done > 0 ? (size_t)done : 0;
}

static void forget(struct alr_successor *successor)
{
    (void)alr_successor_line(successor); /* It keeps the line for the caller. */
    (void)close(successor->descriptor);  /* It was only for reading. */
    successor->descriptor = -1;
    successor->running = false;
}

bool alr_successor_ended(struct alr_successor *successor, uint32_t wait_ms, uint32_t *code)
{
    assert(successor->running);
    int status = 0;
    const int flags = wait_ms == ALR_SUCCESSOR_FOREVER ? 0 : WNOHANG;
    const uint64_t end = alr_platform_now_ms() + wait_ms;
    pid_t done = waitpid((pid_t)successor->id, &status, flags);
    while ((done == 0 && alr_platform_now_ms() < end) || (done == -1 && errno == EINTR)) {
        alr_platform_sleep_ms(WAIT_MS);
        done = waitpid((pid_t)successor->id, &status, flags);
    }
    if (done == 0) {
        return false;
    }
    /* An error is not possible for a child that nobody waited for. */
    *code = done == -1          ? (uint32_t)EXIT_FAILURE
            : WIFEXITED(status) ? (uint32_t)WEXITSTATUS(status)
                                : (uint32_t)SIGNAL_CODE + (uint32_t)WTERMSIG(status);
    forget(successor);
    return true;
}

void alr_successor_stop(struct alr_successor *successor)
{
    uint32_t code = 0;
    if (!successor->running) {
        return;
    }
    (void)kill((pid_t)successor->id, SIGKILL); /* It can be over already. */
    (void)alr_successor_ended(successor, ALR_SUCCESSOR_FOREVER, &code); /* It always ends now. */
}
