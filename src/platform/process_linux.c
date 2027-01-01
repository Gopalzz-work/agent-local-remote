#include "platform/process.h"

#include <assert.h>
#include <ctype.h>
#include <dirent.h>
#include <errno.h>
#include <fcntl.h>
#include <signal.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/mman.h>
#include <sys/prctl.h>
#include <sys/stat.h>
#include <sys/syscall.h>
#include <sys/types.h>
#include <sys/wait.h>
#include <unistd.h>

#include "common/limits.h"
#include "platform/account_linux.h"
#include "platform/linux_common.h"
#include "platform/platform.h"
#include "platform/shell.h"

enum { SIGNAL_CODE = 128, STAT_BYTES = 512, DECIMAL = 10, POWERSHELL_EXTRA_BYTES = 256 };
enum { SEPARATE_ARGUMENTS = 4 };

/* The file descriptors of the launcher. They are larger than each one that the Target Tool uses, and a
 * login file does not use them. */
enum {
    LAUNCH_STREAMS = 900,
    LAUNCH_REPORT = LAUNCH_STREAMS + ALR_PROCESS_STREAMS,
    LAUNCH_PROGRAM = LAUNCH_REPORT + 1,
    LAUNCH_VARIABLES = LAUNCH_PROGRAM + 1
};
/* The arguments of the launcher: "launch", folder, shell, "command" or "program". Then the command or the program
 * with its arguments. Each account can read the arguments of a process, and a variable can be a password. So the
 * variables come in a file with no name: NAME=VALUE and a null character for each one. */
enum { LAUNCH_FIXED = 5, LAUNCH_SHELL_ARGUMENTS = 6, LAUNCH_MODE = 4 };
#define LAUNCH_PROGRAM_PATH "/proc/self/fd/904"
_Static_assert(LAUNCH_PROGRAM == 904, "Change the path above too.");

struct alr_process {
    bool used;
    /* The caller does not need it now, but the kernel still has its result. */
    bool closed;
    bool ready; /* The new process did everything before the start of the program. */
    pid_t pid;  /* 0: it did not start. */
    uint64_t ready_time;
    struct alr_io *report; /* NULL: the new process closed it. */
    struct alr_io *streams[ALR_PROCESS_STREAMS];
    char error[ALR_MAX_RESULT_TEXT_BYTES];
};

/* What the new process could not do. */
enum step { STEP_PREPARE, STEP_FOLDER, STEP_PROGRAM };

/* The new process sends READY through a pipe immediately before it starts the program. A good start closes
 * the pipe. After a problem, it sends FAILED and the text for the person. */
enum report { REPORT_READY = 'R', REPORT_FAILED = 'F' };

/* Both ends of the pipes of a new process. */
struct pipes {
    int own[ALR_PROCESS_STREAMS];
    int other[ALR_PROCESS_STREAMS];
    int report;
    int other_report;
};

struct entry {
    pid_t pid;
    pid_t parent;
    pid_t session;
    bool marked;
};

static struct alr_process processes[ALR_MAX_REQUESTS];
static const char *variables[ALR_MAX_ENVIRONMENT_VARIABLES + 1];

/* The environment of the new process. */

static bool add_variable(const char *entry, size_t *count)
{
    const char *end = strchr(entry, '=');
    if (end == NULL) {
        return true;
    }
    const size_t name = (size_t)(end - entry) + 1;
    for (size_t i = 0; i < *count; i++) {
        if (strncmp(variables[i], entry, name) == 0) {
            return true; /* The first one counts here. */
        }
    }
    if (*count >= ALR_MAX_ENVIRONMENT_VARIABLES) {
        return false;
    }
    variables[*count] = entry;
    (*count)++;
    return true;
}

static bool has_locale(size_t count)
{
    static const char *const names[] = {"LC_ALL=", "LC_CTYPE=", "LANG="};
    for (size_t i = 0; i < count; i++) {
        for (size_t j = 0; j < sizeof names / sizeof names[0]; j++) {
            const size_t length = strlen(names[j]);
            if (strncmp(variables[i], names[j], length) == 0 && variables[i][length] != '\0') {
                return true;
            }
        }
    }
    return false;
}

/* <last>: a login shell does not change the variables after this. */
static bool build_environment(const char *const *added, bool last)
{
    size_t count = 0;
    size_t size = 0;
    while (added[size] != NULL) {
        size++;
    }
    for (size_t i = size; i > 0; i--) {
        if (!add_variable(added[i - 1], &count)) {
            return false;
        }
    }
    for (size_t i = 0; environ[i] != NULL; i++) {
        const bool internal = strncmp(environ[i], ALR_ACCOUNT "=", sizeof ALR_ACCOUNT) == 0;
        if (!internal && !add_variable(environ[i], &count)) {
            return false;
        }
    }
    /* A service possibly has no locale. Then many programs print only ASCII. */
    if (last && !has_locale(count)) {
        if (count >= ALR_MAX_ENVIRONMENT_VARIABLES) {
            return false;
        }
        variables[count] = "LC_CTYPE=C.UTF-8";
        count++;
    }
    variables[count] = NULL;
    return true;
}

/* Pipes. */

static void close_all(int *descriptors, size_t count)
{
    for (size_t i = 0; i < count; i++) {
        if (descriptors[i] != -1) {
            (void)close(descriptors[i]); /* It was never in use, or the new process has a copy. */
            descriptors[i] = -1;
        }
    }
}

static void close_pipes(struct pipes *pipes)
{
    close_all(pipes->own, ALR_PROCESS_STREAMS);
    close_all(pipes->other, ALR_PROCESS_STREAMS);
    close_all(&pipes->report, 1);
    close_all(&pipes->other_report, 1);
}

static bool open_pipes(struct pipes *pipes)
{
    int ends[2] = {-1, -1};
    *pipes = (struct pipes){{-1, -1, -1}, {-1, -1, -1}, -1, -1};
    if (pipe2(ends, O_CLOEXEC) != 0) {
        return false;
    }
    pipes->report = ends[0];
    pipes->other_report = ends[1];
    if (fcntl(pipes->report, F_SETFL, O_NONBLOCK) != 0) {
        return false;
    }
    for (size_t i = 0; i < ALR_PROCESS_STREAMS; i++) {
        if (pipe2(ends, O_CLOEXEC) != 0) {
            return false;
        }
        const size_t own = i == ALR_PROCESS_STDIN ? 1 : 0;
        pipes->own[i] = ends[own];
        pipes->other[i] = ends[1 - own];
        /* Only for this end. The new process gets a normal pipe. */
        if (fcntl(pipes->own[i], F_SETFL, O_NONBLOCK) != 0) {
            return false;
        }
    }
    return true;
}

/* The new process, between fork and exec. */

static const char *reason_of(int error)
{
    switch (error) {
    case ENOENT:
        return "It was not found";
    case EACCES:
        return "The permission is missing";
    case ENOTDIR:
        return "It is not a folder";
    case ENOEXEC:
        return "It is not a program for this system";
    case E2BIG:
        return "The arguments are too long";
    default:
        return "Linux refused it";
    }
}

static _Noreturn void fail(int report, const struct alr_process_options *options, enum step step)
{
    const int error = errno;
    const char *what = "The process";
    const char *name = "";
    if (step == STEP_FOLDER) {
        what = "The working folder";
        name = options->folder == NULL ? "/" : options->folder;
    } else if (step == STEP_PROGRAM) {
        what = "The program";
        name = options->command == NULL ? options->arguments[0] : options->shell;
        name = name == NULL ? "sh" : name;
    }
    char text[ALR_MAX_RESULT_TEXT_BYTES];
    const int length = snprintf(text, sizeof text, "%c%s cannot be used: %s (error %d). %s", REPORT_FAILED, what,
                                reason_of(error), error, name);
    /* A text that is too long is cut. */
    const size_t size = length < 0 ? 0 : (size_t)length;
    /* If this is not possible, the other side sees an end with no reason. */
    (void)!write(report, text, size < sizeof text ? size : sizeof text - 1);
    _exit(EXIT_FAILURE);
}

static bool restore_signals(void)
{
    sigset_t none;
    return signal(SIGPIPE, SIG_DFL) != SIG_ERR && signal(SIGCHLD, SIG_DFL) != SIG_ERR &&
           sigemptyset(&none) == 0 && pthread_sigmask(SIG_SETMASK, &none, NULL) == 0;
}

/* Call it after a failed exec with a search in PATH. A folder in PATH that cannot be read also gives EACCES, and then the
 * program is usually missing. This sets ENOENT, except if one folder has the name. */
static void correct_search_error(const char *name)
{
    const char *folders = getenv("PATH"); /* NOLINT(concurrency-mt-unsafe): this process has one thread. */
    if (errno != EACCES || folders == NULL || strchr(name, '/') != NULL) {
        return;
    }
    const size_t length = strlen(folders);
    for (size_t start = 0, end = 0; start <= length; start = end + 1) {
        end = start + strcspn(folders + start, ":");
        char path[ALR_MAX_PATH_BYTES];
        const int size = snprintf(path, sizeof path, "%.*s/%s", (int)(end - start), folders + start, name);
        if (size > 0 && (size_t)size < sizeof path && end > start && access(path, F_OK) == 0) {
            errno = EACCES;
            return;
        }
    }
    errno = ENOENT;
}

static void run_shell(const char *shell, const char *command)
{
    static char text[ALR_BLOCK_BYTES + POWERSHELL_EXTRA_BYTES];
    if (alr_shell_kind(shell) != ALR_SHELL_POWERSHELL) {
        (void)execlp(shell, shell, "-c", command, (char *)NULL); /* It returns only after an error. */
    } else if (alr_shell_powershell(command, text, sizeof text)) {
        /* As above. */
        (void)execlp(shell, shell, "-NoProfile", "-NonInteractive", "-Command", text, (char *)NULL);
    } else {
        errno = E2BIG;
    }
    correct_search_error(shell);
}

static void run_program(const struct alr_process_options *options)
{
    if (options->command == NULL) {
        (void)execvp(options->arguments[0], (char *const *)options->arguments); /* It returns only after an error. */
        correct_search_error(options->arguments[0]);
    } else if (options->shell != NULL) {
        run_shell(options->shell, options->command);
    } else {
        run_shell("bash", options->command);
        if (errno == ENOENT) {
            run_shell("sh", options->command);
        }
    }
}

/* The last part of each start. The variables are ready. */
static _Noreturn void run_last(const struct alr_process_options *options, int report)
{
    const char ready = REPORT_READY;
    environ = (char **)variables;
    const char *home = getenv("HOME"); /* NOLINT(concurrency-mt-unsafe): this process has one thread. */
    if ((home == NULL || chdir(home) != 0) && chdir("/") != 0) {
        fail(report, options, STEP_FOLDER);
    }
    if (options->folder != NULL && chdir(options->folder) != 0) {
        fail(report, options, STEP_FOLDER);
    }
    if (write(report, &ready, 1) != 1) {
        _exit(EXIT_FAILURE); /* Nobody can read a report. */
    }
    run_program(options);
    fail(report, options, STEP_PROGRAM);
}

/* The process gets its standard streams. It also ends if the Target Tool ends without a warning. A change of the user
 * removes this setting, so call it after the change. */
static bool take_standard(const struct pipes *pipes, pid_t parent)
{
    return prctl(PR_SET_PDEATHSIG, SIGKILL) == 0 && getppid() == parent &&
           dup2(pipes->other[ALR_PROCESS_STDIN], STDIN_FILENO) != -1 &&
           dup2(pipes->other[ALR_PROCESS_STDOUT], STDOUT_FILENO) != -1 &&
           dup2(pipes->other[ALR_PROCESS_STDERR], STDERR_FILENO) != -1;
}

/* Commands of the person. A login shell loads the settings of the person, and then it becomes the launcher:
 * this program again, in the same process. While the login files run, the streams of the command are not the
 * standard streams. So a login file cannot read the input of the command or write into its output. */

/* Returns false if there are too many arguments. */
static bool launch_arguments(const struct alr_process_options *options, const struct alr_account *account,
                             const char **list, size_t size)
{
    size_t count = 0;
    const bool fish = strcmp(alr_account_script(account), "exec \"$@\"") != 0;
    const char *const first[] = {account->shell, "-l", "-c", alr_account_script(account)};
    const char *const fixed[] = {LAUNCH_PROGRAM_PATH, "launch", options->folder == NULL ? "" : options->folder,
                                 options->shell == NULL ? "" : options->shell,
                                 options->command == NULL ? "program" : "command"};
    for (size_t i = 0; i < sizeof first / sizeof first[0]; i++) {
        list[count++] = first[i];
    }
    if (!fish) {
        list[count++] = "alr"; /* $0 of the script. fish has no such argument. */
    }
    for (size_t i = 0; i < sizeof fixed / sizeof fixed[0]; i++) {
        list[count++] = fixed[i];
    }
    if (options->command != NULL) {
        list[count++] = options->command;
    }
    for (size_t i = 0; options->command == NULL && options->arguments[i] != NULL && count < size - 1; i++) {
        list[count++] = options->arguments[i];
    }
    list[count] = NULL;
    return count < size - 2;
}

/* Returns the file with the variables, or -1. */
static int write_variables(const char *const *environment)
{
    const int file = memfd_create("alr", MFD_CLOEXEC);
    bool good = file != -1;
    for (size_t i = 0; good && environment[i] != NULL; i++) {
        good = alr_linux_write_all(file, environment[i], strlen(environment[i]) + 1);
    }
    if (!good && file != -1) {
        (void)close(file); /* It was never in use. */
    }
    return good ? file : -1;
}

/* Returns false if the file is not the one of write_variables. <list> has ALR_MAX_ARGUMENTS + 1 places. */
static bool read_variables(const char **list)
{
    struct stat data;
    size_t count = 0;
    list[0] = NULL;
    if (fstat(LAUNCH_VARIABLES, &data) != 0 || !S_ISREG(data.st_mode)) {
        return false;
    }
    const size_t size = (size_t)data.st_size;
    /* The memory stays until the command starts. */
    const char *text = size == 0 ? "" : mmap(NULL, size, PROT_READ, MAP_PRIVATE, LAUNCH_VARIABLES, 0);
    if (close(LAUNCH_VARIABLES) != 0 || text == MAP_FAILED || (size > 0 && text[size - 1] != '\0')) {
        return false;
    }
    for (size_t at = 0; at < size; at += strlen(text + at) + 1) {
        if (count == ALR_MAX_ARGUMENTS) {
            return false;
        }
        list[count++] = text + at;
    }
    list[count] = NULL;
    return true;
}

static _Noreturn void run_login(const struct alr_process_options *options, const struct alr_account *account,
                                const struct pipes *pipes, pid_t parent)
{
    static const char *list[ALR_MAX_ARGUMENTS + LAUNCH_FIXED + LAUNCH_SHELL_ARGUMENTS + 2];
    const int report = pipes->other_report;
    /* After the change of the user, /proc does not permit this. A path would give the wrong program after an
     * update. */
    const int program = open("/proc/self/exe", O_PATH | O_CLOEXEC);
    const int null = open("/dev/null", O_RDWR | O_CLOEXEC);
    const int added = write_variables(options->environment);
    if (program == -1 || null == -1 || added == -1 || dup2(added, LAUNCH_VARIABLES) == -1 || dup2(program, LAUNCH_PROGRAM) == -1 ||
        dup2(report, LAUNCH_REPORT) == -1 || !alr_account_become(account)) {
        fail(report, options, STEP_PREPARE);
    }
    for (int i = 0; i < ALR_PROCESS_STREAMS; i++) {
        if (dup2(pipes->other[i], LAUNCH_STREAMS + i) == -1 || dup2(null, i) == -1) {
            fail(report, options, STEP_PREPARE);
        }
    }
    /* The change of the user removed this setting. */
    if (prctl(PR_SET_PDEATHSIG, SIGKILL) != 0 || getppid() != parent) {
        fail(report, options, STEP_PREPARE);
    }
    if (!launch_arguments(options, account, list, sizeof list / sizeof list[0])) {
        errno = E2BIG;
        fail(report, options, STEP_PREPARE);
    }
    environ = (char **)variables;
    /* A login file can start with the current folder. It must not be one of the service. */
    if (chdir("/") == 0) {
        (void)execv(list[0], (char *const *)list); /* It returns only after an error. */
    }
    fail(report, options, STEP_PREPARE);
}

bool alr_process_launcher(int argc, char *const argv[], int *code)
{
    *code = EXIT_FAILURE;
    if (argc <= LAUNCH_FIXED || strcmp(argv[1], "launch") != 0) {
        return false;
    }
    const char *const *values = (const char *const *)argv;
    static const char *added[ALR_MAX_ARGUMENTS + 1];
    const char *const *rest = values + LAUNCH_FIXED;
    if (rest[0] == NULL) {
        return true;
    }
    const bool shell = strcmp(values[LAUNCH_MODE], "command") == 0;
    const struct alr_process_options options = {.command = shell ? rest[0] : NULL,
                                                .shell = values[3][0] == '\0' ? NULL : values[3],
                                                .arguments = rest,
                                                .environment = added,
                                                .folder = values[2][0] == '\0' ? NULL : values[2]};
    for (int i = 0; i < ALR_PROCESS_STREAMS; i++) {
        if (dup2(LAUNCH_STREAMS + i, i) == -1 || close(LAUNCH_STREAMS + i) != 0) {
            return true; /* A person started it by hand. */
        }
    }
    if (!read_variables(added) || close(LAUNCH_PROGRAM) != 0 || fcntl(LAUNCH_REPORT, F_SETFD, FD_CLOEXEC) != 0) {
        return true;
    }
    if (!build_environment(added, true)) {
        errno = E2BIG;
        fail(LAUNCH_REPORT, &options, STEP_PREPARE);
    }
    run_last(&options, LAUNCH_REPORT);
}

/* This program again. Nothing of the service can stay open: the streams are the only files of the new process. */
static _Noreturn void run_self(const struct alr_process_options *options, const struct alr_account *account,
                               const struct pipes *pipes, pid_t parent)
{
    enum { ON_EXEC = 4 }; /* CLOSE_RANGE_CLOEXEC. Not each system library has it. */
    static const char *list[SEPARATE_ARGUMENTS + 2] = {"alr-target"};
    const char ready = REPORT_READY;
    const int report = pipes->other_report;
    /* As in run_login: open it with the old rights. */
    const int program = open("/proc/self/exe", O_PATH | O_CLOEXEC);
    for (size_t i = 0; i < SEPARATE_ARGUMENTS && options->arguments[i] != NULL; i++) {
        list[i + 1] = options->arguments[i];
    }
    if (program == -1 || (!account->own && !alr_account_become(account)) || !take_standard(pipes, parent) ||
        chdir("/") != 0) {
        fail(report, options, STEP_PREPARE);
    }
    /* Each file has this setting already. An old kernel does not know the call. */
    (void)syscall(SYS_close_range, STDERR_FILENO + 1, ~0U, ON_EXEC);
    if (write(report, &ready, 1) != 1) {
        _exit(EXIT_FAILURE); /* Nobody can read a report. */
    }
    /* musl has no function for this system call. It returns only after an error. */
    (void)syscall(SYS_execveat, program, "", list, variables, AT_EMPTY_PATH);
    fail(report, options, STEP_PREPARE);
}

static _Noreturn void run_child(const struct alr_process_options *options, const struct alr_account *account,
                                const struct pipes *pipes, pid_t parent)
{
    const int report = pipes->other_report;
    /* The new session has no terminal, so no program can wait there for a password. */
    if (setsid() == -1 || !restore_signals()) {
        fail(report, options, STEP_PREPARE);
    }
    if (options->self) {
        run_self(options, account, pipes, parent);
    }
    if (!account->own) {
        run_login(options, account, pipes, parent);
    }
    if (!take_standard(pipes, parent)) {
        fail(report, options, STEP_PREPARE);
    }
    run_last(options, report);
}

/* This process again. */

static void on_child(int signal_number)
{
    (void)signal_number; /* The signal only ends the wait in alr_io_wait. */
}

static bool prepare(void)
{
    static bool ready;
    sigset_t child;
    const struct sigaction action = {.sa_handler = on_child, .sa_flags = SA_RESTART | SA_NOCLDSTOP};
    if (!ready) {
        /* A write to a command that ended must give an error, and must not stop this program. */
        ready = signal(SIGPIPE, SIG_IGN) != SIG_ERR && sigaction(SIGCHLD, &action, NULL) == 0 &&
                sigemptyset(&child) == 0 && sigaddset(&child, SIGCHLD) == 0 &&
                pthread_sigmask(SIG_BLOCK, &child, NULL) == 0;
    }
    return ready;
}

void alr_linux_collect(void)
{
    for (size_t i = 0; i < ALR_MAX_REQUESTS; i++) {
        if (processes[i].used && processes[i].closed && waitpid(processes[i].pid, NULL, WNOHANG) != 0) {
            processes[i].used = false;
        }
    }
}

static struct alr_process *new_process(void)
{
    for (size_t i = 0; i < ALR_MAX_REQUESTS; i++) {
        if (!processes[i].used) {
            processes[i] = (struct alr_process){.used = true};
            return &processes[i];
        }
    }
    return NULL;
}

static bool take_streams(struct alr_process *process, struct pipes *pipes)
{
    bool complete = true;
    for (size_t i = 0; i < ALR_PROCESS_STREAMS; i++) {
        process->streams[i] = alr_linux_stream(pipes->own[i]);
        pipes->own[i] = -1;
        complete = complete && process->streams[i] != NULL;
    }
    process->report = alr_linux_stream(pipes->report);
    pipes->report = -1;
    return complete && process->report != NULL;
}

static void set_error(struct alr_process *process, const char *text)
{
    /* A text that is too long is cut. */
    (void)snprintf(process->error, sizeof process->error, "%s", text);
}

struct alr_process *alr_process_start(const struct alr_process_options *options)
{
    static struct alr_account account;
    assert(options != NULL && options->environment != NULL);
    assert(options->command != NULL || (options->arguments != NULL && options->arguments[0] != NULL));
    alr_linux_collect();
    struct alr_process *process = new_process();
    if (process == NULL) {
        return NULL;
    }
    struct pipes pipes = {{-1, -1, -1}, {-1, -1, -1}, -1, -1};
    account.own = options->own_account;
    const char *problem = account.own ? NULL : alr_account_find(options->root, &account);
    if (problem != NULL) {
        set_error(process, problem);
    } else if (!build_environment(account.own ? options->environment : account.variables, account.own)) {
        set_error(process, "There are too many environment variables.");
    } else if (!open_pipes(&pipes) || !prepare() || !take_streams(process, &pipes)) {
        set_error(process, "The Target has no more resources.");
    } else {
        const pid_t parent = getpid();
        const pid_t child = fork();
        if (child == 0) {
            run_child(options, &account, &pipes, parent);
        }
        if (child == -1) {
            set_error(process, "The Target has no more resources.");
        } else {
            process->pid = child;
        }
    }
    close_pipes(&pipes);
    return process;
}

struct alr_io *alr_process_io(const struct alr_process *process, enum alr_process_stream stream)
{
    assert(process != NULL && process->used && stream < ALR_PROCESS_STREAMS);
    return process->pid == 0 ? NULL : process->streams[stream];
}

void alr_process_close_io(struct alr_process *process, enum alr_process_stream stream)
{
    assert(process != NULL && process->used && stream < ALR_PROCESS_STREAMS);
    if (process->streams[stream] != NULL) {
        alr_io_close(process->streams[stream]);
        process->streams[stream] = NULL;
    }
}

static void close_report(struct alr_process *process)
{
    if (process->report != NULL) {
        alr_io_close(process->report);
        process->report = NULL;
    }
}

static void read_report(struct alr_process *process)
{
    /* Each write to the pipe arrives complete, because it is small. */
    char text[ALR_MAX_RESULT_TEXT_BYTES + 1];
    size_t size = 0;
    if (process->report == NULL) {
        return;
    }
    const enum alr_io_status status = alr_io_read(process->report, (uint8_t *)text, sizeof text - 1, &size);
    if (status == ALR_IO_CLOSED) {
        close_report(process);
    }
    text[size] = '\0';
    const char *at = text;
    if (*at == REPORT_READY) {
        process->ready = true;
        process->ready_time = alr_platform_now_ms();
        at++;
    }
    if (*at == REPORT_FAILED) {
        set_error(process, at + 1);
    }
}

/* True if the process still has the program of the Target Tool: before the start of the command, or after a start that
 * was not possible. */
static bool before_program(pid_t pid)
{
    char path[STAT_BYTES];
    struct stat own;
    struct stat other;
    const int length = snprintf(path, sizeof path, "/proc/%ld/exe", (long)pid);
    if (length <= 0 || (size_t)length >= sizeof path || stat("/proc/self/exe", &own) != 0) {
        return false;
    }
    if (stat(path, &other) != 0) {
        /* The process ended a moment ago, and the next call finds its report. After each other error, the command has
         * other rights than this process, so it started. */
        return errno == ENOENT;
    }
    return own.st_dev == other.st_dev && own.st_ino == other.st_ino;
}

/* If the report stays open, a program that a login file started possibly holds it. */
static bool starts(const struct alr_process *process)
{
    if (!process->ready) {
        return true;
    }
    const uint64_t now = alr_platform_now_ms();
    if (process->report == NULL || now >= process->ready_time + ALR_PROCESS_START_MS) {
        return false;
    }
    return now < process->ready_time + ALR_PROCESS_REPORT_MS || before_program(process->pid);
}

enum alr_process_state alr_process_state(struct alr_process *process, uint32_t *code)
{
    assert(process != NULL && process->used && code != NULL);
    siginfo_t info = {0};
    if (process->pid == 0) {
        return ALR_PROCESS_FAILED;
    }
    /* The kernel keeps the result until alr_process_close. So no new process gets the same number, and
     * alr_process_kill never stops a wrong process. Look before the report, so that no report is lost. */
    const bool ended =
        waitid(P_PID, (id_t)process->pid, &info, WEXITED | WNOHANG | WNOWAIT) == 0 && info.si_pid != 0;
    read_report(process);
    if (process->ready) {
        /* The text after READY can come alone. Also, alr_io_wait returns for the end of the report only after
         * a read that found nothing. */
        read_report(process);
    }
    if (process->error[0] != '\0') {
        return ALR_PROCESS_FAILED;
    }
    if (ended && !process->ready) {
        set_error(process, "The login files of the user account ended before the command started.");
        return ALR_PROCESS_FAILED;
    }
    if (ended) {
        *code = (uint32_t)info.si_status + (info.si_code == CLD_EXITED ? 0U : (uint32_t)SIGNAL_CODE);
        return ALR_PROCESS_ENDED;
    }
    return starts(process) ? ALR_PROCESS_STARTS : ALR_PROCESS_RUNS;
}

const char *alr_process_error(const struct alr_process *process)
{
    assert(process != NULL && process->used);
    return process->error;
}

/* The processes of a command. */

/* The text is "<pid> (<name>) <state> <parent> <group> <session> ...", and the name can have each
 * character. Returns false for a process that ended. */
static bool parse_entry(char *text, struct entry *entry)
{
    char *at = strrchr(text, ')');
    if (at == NULL || at[1] != ' ' || at[2] == 'Z' || at[2] == '\0') {
        return false;
    }
    at += 3;
    entry->parent = (pid_t)strtol(at, &at, DECIMAL);
    (void)strtol(at, &at, DECIMAL); /* The process group. */
    entry->session = (pid_t)strtol(at, &at, DECIMAL);
    return true;
}

static bool read_entry(const char *name, struct entry *entry)
{
    char text[STAT_BYTES];
    const int length = snprintf(text, sizeof text, "/proc/%s/stat", name);
    if (length <= 0 || (size_t)length >= sizeof text) {
        return false;
    }
    const int file = open(text, O_RDONLY | O_CLOEXEC);
    if (file == -1) {
        return false;
    }
    const ssize_t size = read(file, text, sizeof text - 1);
    (void)close(file); /* It was only for reading. */
    if (size <= 0) {
        return false;
    }
    text[size] = '\0';
    *entry = (struct entry){.pid = (pid_t)strtol(name, NULL, DECIMAL)};
    return parse_entry(text, entry);
}

static size_t read_entries(struct entry *entries, size_t limit)
{
    DIR *folder = opendir("/proc");
    size_t count = 0;
    if (folder == NULL) {
        return 0;
    }
    /* The kernel gives a list with an end. NOLINTNEXTLINE(concurrency-mt-unsafe): one thread. */
    for (struct dirent *item = readdir(folder); item != NULL && count < limit; item = readdir(folder)) {
        if (isdigit((unsigned char)item->d_name[0]) && read_entry(item->d_name, &entries[count])) {
            count++;
        }
    }
    (void)closedir(folder); /* It was only for reading. */
    return count;
}

static bool parent_marked(const struct entry *entries, size_t count, pid_t parent)
{
    for (size_t i = 0; i < count; i++) {
        if (entries[i].pid == parent) {
            return entries[i].marked;
        }
    }
    return false;
}

/* Marks the session of the command, and each process with a marked parent. The second rule finds a
 * process that made its own session. */
static void mark(struct entry *entries, size_t count, pid_t session)
{
    bool changed = true;
    for (size_t round = 0; changed && round < count; round++) {
        changed = false;
        for (size_t i = 0; i < count; i++) {
            if (!entries[i].marked && (entries[i].pid == session || entries[i].session == session ||
                                       parent_marked(entries, count, entries[i].parent))) {
                entries[i].marked = true;
                changed = true;
            }
        }
    }
}

void alr_process_kill(struct alr_process *process)
{
    static struct entry entries[ALR_MAX_SCANNED_PROCESSES];
    assert(process != NULL && process->used);
    if (process->pid == 0) {
        return;
    }
    /* A process can start one more process during the search, so search again until nothing is there. */
    bool found = true;
    for (size_t round = 0; found && round < ALR_KILL_ROUNDS; round++) {
        const size_t count = read_entries(entries, ALR_MAX_SCANNED_PROCESSES);
        mark(entries, count, process->pid);
        found = false;
        for (size_t i = 0; i < count; i++) {
            found = (entries[i].marked && kill(entries[i].pid, SIGKILL) == 0) || found;
        }
    }
    (void)kill(-process->pid, SIGKILL); /* For a system with no /proc. It fails if all ended. */
}

void alr_process_close(struct alr_process *process)
{
    assert(process != NULL && process->used);
    for (size_t i = 0; i < ALR_PROCESS_STREAMS; i++) {
        alr_process_close_io(process, (enum alr_process_stream)i);
    }
    close_report(process);
    process->closed = true;
    process->used = process->pid != 0;
    alr_linux_collect();
}

/* The new process of alr_process_detach. It never returns. */
static _Noreturn void run_separate(const char *const *arguments, int output)
{
    const char *values[SEPARATE_ARGUMENTS + 2] = {"alr-target"};
    for (size_t i = 0; i < SEPARATE_ARGUMENTS && arguments[i] != NULL; i++) {
        values[i + 1] = arguments[i];
    }
    /* The second fork gives the program to init, so this process never has to wait for it. */
    const pid_t child = fork();
    if (child != 0) {
        _exit(child == -1 ? EXIT_FAILURE : EXIT_SUCCESS);
    }
    const int null = open("/dev/null", O_RDWR | O_CLOEXEC);
    if (setsid() != -1 && chdir("/") == 0 && null != -1 && dup2(null, STDIN_FILENO) != -1 &&
        dup2(output, STDOUT_FILENO) != -1 && dup2(null, STDERR_FILENO) != -1 && restore_signals() &&
        /* musl has no function for this system call. */
        syscall(SYS_close_range, STDERR_FILENO + 1, ~0U, 0U) == 0) {
        /* This name is correct also after an update replaced the file. */
        (void)execv("/proc/self/exe", (char *const *)values); /* It returns only after an error. */
    }
    _exit(EXIT_FAILURE);
}

bool alr_process_report(const char *text)
{
    const size_t size = strlen(text);
    /* Without this, the write would stop the process. A small write to a pipe is always complete. */
    return signal(SIGPIPE, SIG_IGN) != SIG_ERR && write(STDOUT_FILENO, text, size) == (ssize_t)size;
}

struct alr_io *alr_process_detach(const char *const *arguments)
{
    int ends[2] = {-1, -1};
    int status = 0;
    if (pipe2(ends, O_CLOEXEC) != 0) {
        return NULL;
    }
    const pid_t child = fork();
    if (child == 0) {
        run_separate(arguments, ends[1]);
    }
    (void)close(ends[1]); /* The new process has a copy. */
    pid_t done = child == -1 ? -1 : waitpid(child, &status, 0);
    while (child != -1 && done == -1 && errno == EINTR) {
        done = waitpid(child, &status, 0);
    }
    if (done == -1 || !WIFEXITED(status) || WEXITSTATUS(status) != EXIT_SUCCESS) {
        (void)close(ends[0]); /* It was never in use. */
        return NULL;
    }
    return alr_linux_stream(ends[0]);
}
