#include "platform/platform.h"

#include <errno.h>
#include <fcntl.h>
#include <signal.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/syscall.h>
#include <sys/types.h>
#include <sys/wait.h>
#include <time.h>
#include <unistd.h>

#include "common/bytes.h"
#include "common/limits.h"
#include "platform/files.h"
#include "platform/program_path.h"

bool alr_platform_start(int argc, char *const argv[], struct alr_arguments *arguments)
{
    arguments->count = argc;
    arguments->values = (const char *const *)argv;
    return argc > 0;
}

uint64_t alr_platform_now_ms(void)
{
    struct timespec now = {0};
    if (clock_gettime(CLOCK_MONOTONIC, &now) != 0) {
        abort(); /* Linux always has this clock. No time limit works without it. */
    }
    return ((uint64_t)now.tv_sec * 1000U) + ((uint64_t)now.tv_nsec / 1000000U);
}

void alr_platform_sleep_ms(uint32_t time)
{
    const struct timespec wait = {.tv_sec = (time_t)(time / 1000U),
                                  .tv_nsec = (long)(time % 1000U) * 1000000L};
    (void)nanosleep(&wait, NULL); /* A signal can end the sleep early. Each caller sleeps in a loop. */
}

bool alr_platform_environment(const char *name, char *value, size_t size)
{
    /* The programs have one thread and never change the environment. */
    const char *text = getenv(name); /* NOLINT(concurrency-mt-unsafe) */
    const size_t length = text == NULL ? 0 : strlen(text);
    if (length >= size) {
        return false;
    }
    if (length > 0) {
        alr_copy(value, text, length);
    }
    value[length] = '\0';
    return true;
}

bool alr_platform_current_folder(char *path, size_t size)
{
    return getcwd(path, size) != NULL;
}

static bool is_program(const char *folder, size_t length, char *path, size_t size)
{
    char copy[ALR_MAX_PATH_BYTES];
    if (length == 0 || length >= sizeof copy || folder[0] != '/') {
        return false; /* A relative folder depends on the current folder. */
    }
    alr_copy(copy, folder, length);
    copy[length] = '\0';
    return alr_path_join(copy, "bun", path, size) && access(path, X_OK) == 0;
}

bool alr_platform_find_bun(char *path, size_t size)
{
    char home[ALR_MAX_PATH_BYTES];
    char folder[ALR_MAX_PATH_BYTES];
    /* The programs have one thread and never change the environment. */
    const char *folders = getenv("PATH"); /* NOLINT(concurrency-mt-unsafe) */
    while (folders != NULL) {
        const char *end = strchr(folders, ':');
        if (is_program(folders, end == NULL ? strlen(folders) : (size_t)(end - folders), path, size)) {
            return true;
        }
        folders = end == NULL ? NULL : end + 1;
    }
    return alr_platform_environment("HOME", home, sizeof home) &&
           alr_path_join(home, ".bun/bin", folder, sizeof folder) &&
           is_program(folder, strlen(folder), path, size);
}

bool alr_platform_computer_name(char *name, size_t size)
{
    /* A name that is too long can have no null character. */
    name[size - 1] = '\0';
    return gethostname(name, size - 1) == 0;
}

bool alr_platform_user_folder(char *path, size_t size)
{
    char base[ALR_MAX_PATH_BYTES];
    if (!alr_platform_environment("XDG_STATE_HOME", base, sizeof base)) {
        return false;
    }
    if (base[0] == '/') {
        return alr_path_join(base, "alr", path, size);
    }
    return alr_platform_environment("HOME", base, sizeof base) && base[0] == '/' &&
           alr_path_join(base, ".local/state/alr", path, size);
}

bool alr_program_path(const char *program, char *path, size_t size)
{
    char self[ALR_MAX_PATH_BYTES];
    const ssize_t length = readlink("/proc/self/exe", self, sizeof self - 1);
    if (length <= 0 || (size_t)length >= sizeof self - 1) {
        return false;
    }
    self[length] = '\0';
    char *end = strrchr(self, '/');
    if (end == NULL) {
        return false;
    }
    *end = '\0';
    return alr_path_join(self, program, path, size);
}

/* The new process has no terminal, and no open file of the old process. */
static bool detach(void)
{
    if (setsid() == -1 || chdir("/") != 0) {
        return false;
    }
    const int null = open("/dev/null", O_RDWR | O_CLOEXEC);
    if (null == -1 || dup2(null, STDIN_FILENO) == -1 || dup2(null, STDOUT_FILENO) == -1 ||
        dup2(null, STDERR_FILENO) == -1) {
        return false;
    }
    /* musl has no function for this system call. */
    return syscall(SYS_close_range, STDERR_FILENO + 1, ~0U, 0U) == 0;
}

bool alr_platform_start_background(const char *program, const char *argument)
{
    char path[ALR_MAX_PATH_BYTES];
    if (!alr_program_path(program, path, sizeof path) || access(path, X_OK) != 0) {
        return false;
    }
    const pid_t child = fork();
    if (child == -1) {
        return false;
    }
    if (child == 0) {
        /* The second fork gives the program to init, so this process never has to wait for it. */
        const pid_t grandchild = fork();
        if (grandchild != 0) {
            _exit(grandchild == -1 ? EXIT_FAILURE : EXIT_SUCCESS);
        }
        if (detach()) {
            (void)execl(path, path, argument, (char *)NULL); /* It returns only after an error. */
        }
        _exit(EXIT_FAILURE);
    }
    int status = 0;
    pid_t done = waitpid(child, &status, 0);
    while (done == -1 && errno == EINTR) {
        done = waitpid(child, &status, 0);
    }
    return done == child && WIFEXITED(status) && WEXITSTATUS(status) == EXIT_SUCCESS;
}

bool alr_platform_own_program(char *path, size_t size)
{
    /* It is correct also after an update replaced the file. */
    const int length = snprintf(path, size, "/proc/self/exe");
    return length > 0 && (size_t)length < size;
}

uint32_t alr_platform_process_id(void)
{
    return (uint32_t)getpid();
}

bool alr_platform_errors_to_file(const char *path)
{
    return freopen(path, "w", stderr) != NULL && setvbuf(stderr, NULL, _IONBF, 0) == 0;
}
