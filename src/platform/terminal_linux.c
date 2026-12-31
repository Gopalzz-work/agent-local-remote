#include "platform/terminal.h"

#include <errno.h>
#include <fcntl.h>
#include <signal.h>
#include <stdlib.h>
#include <string.h>
#include <sys/types.h>
#include <sys/wait.h>
#include <termios.h>
#include <unistd.h>

#include "common/limits.h"
#include "platform/platform.h"
#include "platform/program_path.h"

enum { WAIT_POLL_MS = 20 };

static int terminal = -1;
static bool from_stdin;
static volatile sig_atomic_t interrupted;

static bool is_test(void)
{
    char text[4];
    return alr_platform_environment("ALR_TEST_PASSWORD_INPUT", text, sizeof text) && strcmp(text, "1") == 0;
}

bool alr_terminal_open(void)
{
    from_stdin = is_test();
    terminal = from_stdin ? STDIN_FILENO : open("/dev/tty", O_RDWR | O_CLOEXEC);
    return terminal != -1;
}

void alr_terminal_close(void)
{
    if (!from_stdin && terminal != -1) {
        (void)close(terminal); /* The person already saw all text. */
    }
    terminal = -1;
}

void alr_terminal_tell(const char *text)
{
    size_t done = 0;
    const size_t size = strlen(text);
    while (!from_stdin && done < size) {
        const ssize_t part = write(terminal, text + done, size - done);
        if (part < 0 && errno != EINTR) {
            return; /* The terminal closed. The next question finds it. */
        }
        done += part > 0 ? (size_t)part : 0;
    }
}

/* One byte at a time, so that no other buffer gets the secret and the next line stays there. */
static bool read_line(char *line, size_t size)
{
    size_t used = 0;
    for (;;) {
        char next = '\0';
        const ssize_t part = read(terminal, &next, 1);
        if (part < 0 && errno == EINTR && interrupted == 0) {
            continue;
        }
        if (part <= 0) {
            return false;
        }
        if (next == '\n') {
            line[used] = '\0';
            return true;
        }
        if (used < size - 1) {
            line[used] = next;
            used++;
        }
    }
}

static void on_signal(int number)
{
    (void)number;
    interrupted = 1;
}

/* Without the handler, Ctrl+C would leave a terminal that shows no text. */
static bool ask_hidden(const char *question, char *answer, size_t size)
{
    const struct sigaction stop = {.sa_handler = on_signal};
    struct sigaction old_interrupt;
    struct sigaction old_terminate;
    struct termios normal;
    if (tcgetattr(terminal, &normal) != 0 || sigaction(SIGINT, &stop, &old_interrupt) != 0 ||
        sigaction(SIGTERM, &stop, &old_terminate) != 0) {
        return false;
    }
    struct termios hidden = normal;
    hidden.c_lflag &= ~(tcflag_t)(ECHO | ECHONL);
    interrupted = 0;
    bool complete = tcsetattr(terminal, TCSAFLUSH, &hidden) == 0;
    if (complete) {
        alr_terminal_tell(question); /* An answer that comes after the question is never lost. */
        complete = read_line(answer, size);
    }
    const bool restored = tcsetattr(terminal, TCSAFLUSH, &normal) == 0;
    return sigaction(SIGINT, &old_interrupt, NULL) == 0 && sigaction(SIGTERM, &old_terminate, NULL) == 0 &&
           restored && complete;
}

bool alr_terminal_ask(const char *question, char *answer, size_t size)
{
    answer[0] = '\0';
    if (from_stdin) {
        return read_line(answer, size);
    }
    const bool complete = ask_hidden(question, answer, size);
    alr_terminal_tell("\n");
    return complete;
}

static enum alr_window_status wait_for(pid_t child, uint32_t wait_ms, int *code)
{
    const uint64_t end = alr_platform_now_ms() + wait_ms;
    int status = 0;
    pid_t done = waitpid(child, &status, WNOHANG);
    while (done == 0 || (done == -1 && errno == EINTR)) {
        if (alr_platform_now_ms() >= end) {
            (void)kill(child, SIGKILL); /* It fails only if the program ended now. */
            (void)waitpid(child, &status, 0);
            return ALR_WINDOW_TIMEOUT;
        }
        alr_platform_sleep_ms(WAIT_POLL_MS);
        done = waitpid(child, &status, WNOHANG);
    }
    *code = done == child && WIFEXITED(status) ? WEXITSTATUS(status) : EXIT_FAILURE;
    return ALR_WINDOW_ENDED;
}

enum alr_window_status alr_terminal_window(const char *program, const char *command, const char *argument,
                                           uint32_t wait_ms, int *code)
{
    char path[ALR_MAX_PATH_BYTES];
    /* Linux has no terminal window that each system has. The Controller is a Windows PC in this version. */
    if (!is_test() || !alr_program_path(program, path, sizeof path)) {
        return ALR_WINDOW_NOT_STARTED;
    }
    const pid_t child = fork();
    if (child == -1) {
        return ALR_WINDOW_NOT_STARTED;
    }
    if (child == 0) {
        (void)execl(path, path, command, argument, (char *)NULL); /* It returns only after an error. */
        _exit(EXIT_FAILURE);
    }
    return wait_for(child, wait_ms, code);
}
