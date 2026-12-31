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
#include <sys/prctl.h>
#include <sys/syscall.h>
#include <sys/types.h>
#include <sys/wait.h>
#include <unistd.h>

#include "common/limits.h"
#include "platform/linux_common.h"
#include "platform/shell.h"

enum { SIGNAL_CODE = 128, STAT_BYTES = 512, KILL_ROUNDS = 5, DECIMAL = 10, POWERSHELL_EXTRA_BYTES = 256 };
enum { SEPARATE_ARGUMENTS = 4 };

struct alr_process {
    bool used;
    /* The caller does not need it now, but the kernel still has its result. */
    bool closed;
    pid_t pid; /* 0: it did not start. */
    struct alr_io *streams[ALR_PROCESS_STREAMS];
    char error[ALR_MAX_RESULT_TEXT_BYTES];
};

/* What the new process could not do. It sends this through a pipe that a good start closes. */
enum step { STEP_PREPARE, STEP_FOLDER, STEP_PROGRAM };
struct failure {
    enum step step;
    int error;
};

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

static bool build_environment(const char *const *added)
{
    size_t count = 0;
    size_t last = 0;
    while (added[last] != NULL) {
        last++;
    }
    for (size_t i = last; i > 0; i--) {
        if (!add_variable(added[i - 1], &count)) {
            return false;
        }
    }
    for (size_t i = 0; environ[i] != NULL; i++) {
        if (!add_variable(environ[i], &count)) {
            return false;
        }
    }
    /* A service possibly has no locale. Then many programs print only ASCII. */
    if (!has_locale(count)) {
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

static _Noreturn void fail(int report, enum step step)
{
    const struct failure failure = {.step = step, .error = errno};
    /* If this is not possible, the other side sees an end with no reason. */
    (void)!write(report, &failure, sizeof failure);
    _exit(EXIT_FAILURE);
}

static bool restore_signals(void)
{
    sigset_t none;
    return signal(SIGPIPE, SIG_DFL) != SIG_ERR && signal(SIGCHLD, SIG_DFL) != SIG_ERR &&
           sigemptyset(&none) == 0 && pthread_sigmask(SIG_SETMASK, &none, NULL) == 0;
}

static void run_shell(const char *shell, const char *command)
{
    static char text[ALR_BLOCK_BYTES + POWERSHELL_EXTRA_BYTES];
    if (alr_shell_kind(shell) != ALR_SHELL_POWERSHELL) {
        (void)execlp(shell, shell, "-c", command, (char *)NULL); /* It returns only after an error. */
    } else if (alr_shell_powershell(command, text, sizeof text)) {
        (void)execlp(shell, shell, "-NoProfile", "-NonInteractive", "-Command", text, (char *)NULL);
    } else {
        errno = E2BIG;
    }
}

static void run_program(const struct alr_process_options *options)
{
    if (options->command == NULL) {
        (void)execvp(options->arguments[0], (char *const *)options->arguments);
    } else if (options->shell != NULL) {
        run_shell(options->shell, options->command);
    } else {
        run_shell("bash", options->command);
        if (errno == ENOENT) {
            run_shell("sh", options->command);
        }
    }
}

static _Noreturn void run_child(const struct alr_process_options *options, const struct pipes *pipes,
                                pid_t parent)
{
    const int report = pipes->other_report;
    /* The new session has no terminal, so no program can wait there for a password. The command also
     * ends if the Target Tool ends without a warning. */
    if (setsid() == -1 || prctl(PR_SET_PDEATHSIG, SIGKILL) != 0 || getppid() != parent ||
        dup2(pipes->other[ALR_PROCESS_STDIN], STDIN_FILENO) == -1 ||
        dup2(pipes->other[ALR_PROCESS_STDOUT], STDOUT_FILENO) == -1 ||
        dup2(pipes->other[ALR_PROCESS_STDERR], STDERR_FILENO) == -1 || !restore_signals()) {
        fail(report, STEP_PREPARE);
    }
    environ = (char **)variables;
    const char *home = getenv("HOME"); /* NOLINT(concurrency-mt-unsafe): this process has one thread. */
    if ((home == NULL || chdir(home) != 0) && chdir("/") != 0) {
        fail(report, STEP_FOLDER);
    }
    if (options->folder != NULL && chdir(options->folder) != 0) {
        fail(report, STEP_FOLDER);
    }
    run_program(options);
    fail(report, STEP_PROGRAM);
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

static void explain(struct alr_process *process, const struct alr_process_options *options,
                    const struct failure *failure)
{
    const char *what = "The process";
    const char *name = "";
    if (failure->step == STEP_FOLDER) {
        what = "The working folder";
        name = options->folder == NULL ? "/" : options->folder;
    } else if (failure->step == STEP_PROGRAM) {
        what = "The program";
        name = options->command == NULL ? options->arguments[0] : options->shell;
        name = name == NULL ? "sh" : name;
    }
    /* A text that is too long is cut. */
    (void)snprintf(process->error, sizeof process->error, "%s cannot be used: %s (error %d). %s", what,
                   reason_of(failure->error), failure->error, name);
}

/* Waits until the new process runs its program. This needs only a moment, because the process does
 * nothing else before that. */
static bool read_report(int report, struct failure *failure)
{
    ssize_t size = read(report, failure, sizeof *failure);
    while (size == -1 && errno == EINTR) {
        size = read(report, failure, sizeof *failure);
    }
    return size == 0; /* The start of the program closed the pipe. */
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
    return complete;
}

static void start(struct alr_process *process, const struct alr_process_options *options,
                  struct pipes *pipes)
{
    struct failure failure = {.step = STEP_PREPARE};
    const pid_t parent = getpid();
    const pid_t child = fork();
    if (child == 0) {
        run_child(options, pipes, parent);
    }
    failure.error = errno;
    close_all(pipes->other, ALR_PROCESS_STREAMS);
    close_all(&pipes->other_report, 1);
    if (child != -1 && read_report(pipes->report, &failure)) {
        process->pid = child;
        return;
    }
    if (child != -1) {
        (void)waitpid(child, NULL, 0); /* It ended after its report, and its result is not important. */
    }
    explain(process, options, &failure);
}

struct alr_process *alr_process_start(const struct alr_process_options *options)
{
    assert(options != NULL && options->environment != NULL);
    assert(options->command != NULL || (options->arguments != NULL && options->arguments[0] != NULL));
    alr_linux_collect();
    struct alr_process *process = new_process();
    if (process == NULL) {
        return NULL;
    }
    struct pipes pipes;
    const bool ready = open_pipes(&pipes) && prepare() && take_streams(process, &pipes);
    if (!build_environment(options->environment)) {
        (void)snprintf(process->error, sizeof process->error, "There are too many environment variables.");
    } else if (!ready) {
        (void)snprintf(process->error, sizeof process->error, "The Target has no more resources.");
    } else {
        start(process, options, &pipes);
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

enum alr_process_state alr_process_state(struct alr_process *process, uint32_t *code)
{
    assert(process != NULL && process->used && code != NULL);
    siginfo_t info = {0};
    if (process->pid == 0) {
        return ALR_PROCESS_FAILED;
    }
    /* The kernel keeps the result until alr_process_close. So no new process gets the same number, and
     * alr_process_kill never stops a wrong process. */
    if (waitid(P_PID, (id_t)process->pid, &info, WEXITED | WNOHANG | WNOWAIT) != 0 || info.si_pid == 0) {
        return ALR_PROCESS_RUNS;
    }
    *code = (uint32_t)info.si_status + (info.si_code == CLD_EXITED ? 0U : (uint32_t)SIGNAL_CODE);
    return ALR_PROCESS_ENDED;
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
    for (size_t round = 0; found && round < KILL_ROUNDS; round++) {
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

bool alr_process_launcher(int *code)
{
    *code = 0; /* Linux needs no process between the Target Tool and the command. */
    return false;
}
