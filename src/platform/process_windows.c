#include "platform/process.h"

#include <assert.h>
#include <ctype.h>
#include <stdio.h>
#include <string.h>
#include <wchar.h>

#include "platform/windows_account.h"

#include "platform/files.h"
#include "platform/platform.h"
#include "platform/shell.h"

/* Windows gives each console program the code page of its console, and the default is an old one. A
 * process can set it only for its own console. So each command gets a small process of its own, the
 * launcher: it has a hidden console with UTF-8, starts the command there, and returns its exit code. */

enum { TEXT_BYTES = 2 * ALR_MAX_COMMAND_LINE_CHARS, ATTRIBUTE_BYTES = 256, HANDLES = ALR_PROCESS_STREAMS + 1 };

#define LAUNCH_WORD L"launch "

struct alr_process {
    bool used;
    bool killed;
    HANDLE job;
    HANDLE process; /* The launcher. NULL: it did not start. */
    HANDLE waiter;
    struct alr_windows_account account;
    struct alr_io *streams[ALR_PROCESS_STREAMS];
    struct alr_io *report; /* The launcher tells here if the command started. NULL after that. */
    char program[ALR_MAX_PATH_BYTES];
    char error[ALR_MAX_RESULT_TEXT_BYTES];
};

/* A text that grows. <full> tells that a part did not fit. */
struct text {
    size_t used;
    bool full;
    char data[TEXT_BYTES];
};

static struct alr_process processes[ALR_MAX_REQUESTS];

/* The command line. A program gets one text from Windows, and divides it with the rules of the
 * Microsoft C runtime. */

static void put(struct text *text, char character, size_t times)
{
    for (size_t i = 0; i < times; i++) {
        if (text->used + 1 >= sizeof text->data) {
            text->full = true;
            return;
        }
        text->data[text->used] = character;
        text->used++;
    }
    text->data[text->used] = '\0';
}

static void put_text(struct text *text, const char *part)
{
    for (size_t i = 0; part[i] != '\0' && !text->full; i++) {
        put(text, part[i], 1);
    }
}

/* Backslashes are special only before a quote: there, each one needs a second one. */
static void put_quoted(struct text *text, const char *argument)
{
    size_t slashes = 0;
    put(text, '"', 1);
    for (size_t i = 0; argument[i] != '\0' && !text->full; i++) {
        if (argument[i] == '\\') {
            slashes++;
            continue;
        }
        put(text, '\\', argument[i] == '"' ? (2 * slashes) + 1 : slashes);
        put(text, argument[i], 1);
        slashes = 0;
    }
    put(text, '\\', 2 * slashes);
    put(text, '"', 1);
}

static void put_argument(struct text *text, const char *argument)
{
    put(text, ' ', 1);
    if (argument[0] == '\0' || strpbrk(argument, " \t\n\v\"") != NULL) {
        put_quoted(text, argument);
    } else {
        put_text(text, argument); /* Some old programs do not understand quotes. */
    }
}

/* Windows starts cmd for a batch file, and cmd divides the arguments with other rules. Then no quotes
 * are correct for each argument. Windows ignores points and spaces at the end of the name. */
static bool is_batch(const char *program)
{
    size_t end = strlen(program);
    while (end > 0 && (program[end - 1] == '.' || program[end - 1] == ' ')) {
        end--;
    }
    if (end < 4 || program[end - 4] != '.') {
        return false;
    }
    char small[4] = "";
    for (size_t i = 0; i < 3; i++) {
        small[i] = (char)tolower((unsigned char)program[end - 3 + i]);
    }
    return strcmp(small, "bat") == 0 || strcmp(small, "cmd") == 0;
}

static bool fail(struct alr_process *process, const char *text)
{
    /* A text that is too long is cut. */
    (void)snprintf(process->error, sizeof process->error, "%s", text);
    return false;
}

/* The program is always in quotes. Without them, Windows would try each part of a path with spaces. */
static bool put_program(struct alr_process *process, struct text *text, const char *program)
{
    const int length = snprintf(process->program, sizeof process->program, "%s", program);
    if (program[0] == '\0' || strchr(program, '"') != NULL || length < 0 ||
        (size_t)length >= sizeof process->program) {
        return fail(process, "The name of the program is not correct.");
    }
    put(text, '"', 1);
    put_text(text, program);
    put(text, '"', 1);
    return true;
}

/* A path for a shell that is a part of Windows. Without it, Windows would first search in the working
 * folder. */
static bool shell_path(const char *shell, char *path, size_t size)
{
    char system[ALR_MAX_PATH_BYTES];
    wchar_t wide[ALR_MAX_PATH_BYTES];
    const UINT length = GetSystemDirectoryW(wide, ALR_MAX_PATH_BYTES);
    const char *name = _stricmp(shell, "cmd") == 0          ? "cmd.exe"
                       : _stricmp(shell, "powershell") == 0 ? "WindowsPowerShell\\v1.0\\powershell.exe"
                                                            : NULL;
    if (name == NULL) {
        const int copied = snprintf(path, size, "%s", shell);
        return copied > 0 && (size_t)copied < size;
    }
    return length > 0 && length < ALR_MAX_PATH_BYTES &&
           WideCharToMultiByte(CP_UTF8, 0, wide, -1, system, (int)sizeof system, NULL, NULL) > 0 &&
           alr_path_join(system, name, path, size);
}

static bool put_shell(struct alr_process *process, struct text *text, const char *shell, const char *command)
{
    static char wrapped[TEXT_BYTES];
    char path[ALR_MAX_PATH_BYTES];
    if (!shell_path(shell, path, sizeof path)) {
        return fail(process, "The name of the shell is not correct.");
    }
    if (!put_program(process, text, path)) {
        return false;
    }
    switch (alr_shell_kind(shell)) {
    case ALR_SHELL_CMD:
        if (strpbrk(command, "\r\n") != NULL) {
            return fail(process, "cmd reads only the first line of a command. Use & between the commands.");
        }
        put_text(text, " /d /s /c \""); /* With /s, cmd removes only the first and the last quote. */
        put_text(text, command);
        put(text, '"', 1);
        return true;
    case ALR_SHELL_POWERSHELL:
        if (!alr_shell_powershell(command, wrapped, sizeof wrapped)) {
            return fail(process, "The command is too long.");
        }
        put_text(text, " -NoProfile -NonInteractive -Command");
        put_argument(text, wrapped);
        return true;
    case ALR_SHELL_POSIX:
    default:
        put_text(text, " -c");
        put_argument(text, command);
        return true;
    }
}

static bool put_command(struct alr_process *process, struct text *text,
                        const struct alr_process_options *options)
{
    if (options->command != NULL) {
        return put_shell(process, text, options->shell == NULL ? "powershell" : options->shell,
                         options->command);
    }
    if (is_batch(options->arguments[0])) {
        return fail(process, "A batch file needs a shell. Use the shell cmd.");
    }
    if (!put_program(process, text, options->arguments[0])) {
        return false;
    }
    for (size_t i = 1; options->arguments[i] != NULL; i++) {
        put_argument(text, options->arguments[i]);
    }
    return true;
}

/* "<this program>" launch <handle> <command line> */
static bool build_line(struct alr_process *process, const struct alr_process_options *options,
                       const wchar_t *self, HANDLE report, wchar_t *line)
{
    static struct text text;
    static wchar_t wide[ALR_MAX_COMMAND_LINE_CHARS];
    text.used = 0;
    text.full = false;
    if (!put_command(process, &text, options)) {
        return false;
    }
    if (text.full) {
        return fail(process, "The command is too long.");
    }
    if (!alr_windows_wide(text.data, wide, ALR_MAX_COMMAND_LINE_CHARS)) {
        return fail(process, "The command is too long, or it is not correct UTF-8.");
    }
    if (swprintf(line, ALR_MAX_COMMAND_LINE_CHARS, L"\"%ls\" " LAUNCH_WORD L"%zu %ls", self,
                 (size_t)report, wide) < 0) {
        return fail(process, "The command is too long.");
    }
    return true;
}

/* The environment: texts with a null character after each one, and one more at the end. */

struct block {
    size_t used;
    bool wrong;
    wchar_t data[ALR_MAX_ENVIRONMENT_CHARS];
};

/* The name ends at the first "=" that is not the first character: Windows has names such as "=C:". */
static int name_length(const wchar_t *entry)
{
    const wchar_t *end = entry[0] == L'\0' ? NULL : wcschr(entry + 1, L'=');
    return end == NULL ? 0 : (int)(end - entry);
}

static void add_variable(struct block *block, const wchar_t *entry)
{
    const int length = name_length(entry);
    const size_t size = wcslen(entry) + 1;
    for (size_t at = 0; at < block->used; at += wcslen(block->data + at) + 1) {
        if (CompareStringOrdinal(block->data + at, name_length(block->data + at), entry, length, TRUE) ==
            CSTR_EQUAL) {
            return; /* The first one counts here. */
        }
    }
    if (length == 0 || size >= ALR_MAX_ENVIRONMENT_CHARS - block->used) {
        block->wrong = true;
        return;
    }
    (void)wmemcpy(block->data + block->used, entry, size); /* It returns only its first argument. */
    block->used += size;
    block->data[block->used] = L'\0';
}

static wchar_t *build_environment(const char *const *added, const struct alr_windows_account *account)
{
    static struct block block;
    static wchar_t wide[ALR_MAX_COMMAND_LINE_CHARS];
    size_t last = 0;
    block.used = 0;
    block.wrong = false;
    while (added[last] != NULL) {
        last++;
    }
    for (size_t i = last; i > 0; i--) {
        if (!alr_windows_wide(added[i - 1], wide, ALR_MAX_COMMAND_LINE_CHARS)) {
            return NULL;
        }
        add_variable(&block, wide);
    }
    wchar_t *own = alr_windows_account_environment(account);
    if (own == NULL) {
        return NULL;
    }
    for (const wchar_t *entry = own; *entry != L'\0'; entry += wcslen(entry) + 1) {
        add_variable(&block, entry);
    }
    alr_windows_account_environment_free(account, own);
    /* Python does not use the code page of the console when its output is a pipe. */
    add_variable(&block, L"PYTHONIOENCODING=utf-8");
    return block.wrong ? NULL : block.data;
}

/* The working folder. */

static bool find_folder(const char *folder, const struct alr_windows_account *account, wchar_t *wide)
{
    char home[ALR_MAX_PATH_BYTES];
    char path[ALR_MAX_PATH_BYTES];
    if (folder != NULL && alr_path_absolute(folder)) {
        return alr_windows_wide(folder, wide, ALR_MAX_PATH_BYTES);
    }
    if (!alr_windows_account_home(account, home, sizeof home)) {
        return false;
    }
    if (home[0] == '\0') {
        (void)snprintf(home, sizeof home, "C:\\"); /* It always fits. */
    }
    return alr_path_join(home, folder == NULL ? "." : folder, path, sizeof path) &&
           alr_windows_wide(path, wide, ALR_MAX_PATH_BYTES);
}

/* The start. */

static void explain(struct alr_process *process, DWORD error)
{
    const char *reason = "Windows refused it";
    switch (error) {
    case ERROR_FILE_NOT_FOUND:
    case ERROR_PATH_NOT_FOUND:
        reason = "It was not found";
        break;
    case ERROR_ACCESS_DENIED:
        reason = "The permission is missing";
        break;
    case ERROR_BAD_EXE_FORMAT:
        reason = "It is not a program for this system";
        break;
    case ERROR_ELEVATION_REQUIRED:
        reason = "It needs administrator rights";
        break;
    default:
        break;
    }
    /* A text that is too long is cut. */
    (void)snprintf(process->error, sizeof process->error, "The program cannot be used: %s (error %lu). %s",
                   reason, error, process->program);
}

static bool set_job_limits(HANDLE job, DWORD flags)
{
    JOBOBJECT_EXTENDED_LIMIT_INFORMATION limits = {.BasicLimitInformation = {.LimitFlags = flags}};
    return SetInformationJobObject(job, JobObjectExtendedLimitInformation, &limits, sizeof limits) != 0;
}

static void CALLBACK on_end(void *parameter, BOOLEAN timeout)
{
    (void)parameter;
    (void)timeout;
    alr_windows_wake();
}

/* <handles>: the three streams, then the report. The new process gets only the first <count> of them, and it is in
 * the job from its first moment. */
static bool create(struct alr_process *process, wchar_t *line, wchar_t *environment, const wchar_t *folder,
                   HANDLE *handles, size_t count)
{
    static _Alignas(16) BYTE memory[ATTRIBUTE_BYTES];
    LPPROC_THREAD_ATTRIBUTE_LIST list = (LPPROC_THREAD_ATTRIBUTE_LIST)(void *)memory;
    SIZE_T size = sizeof memory;
    STARTUPINFOEXW start = {.StartupInfo = {.cb = sizeof start,
                                            .lpDesktop = process->account.desktop,
                                            .dwFlags = STARTF_USESTDHANDLES,
                                            .hStdInput = handles[ALR_PROCESS_STDIN],
                                            .hStdOutput = handles[ALR_PROCESS_STDOUT],
                                            .hStdError = handles[ALR_PROCESS_STDERR]},
                            .lpAttributeList = list};
    PROCESS_INFORMATION created = {0};
    if (!InitializeProcThreadAttributeList(list, 2, 0, &size)) {
        return false;
    }
    const DWORD flags = CREATE_NO_WINDOW | CREATE_UNICODE_ENVIRONMENT | EXTENDED_STARTUPINFO_PRESENT;
    const bool good =
        UpdateProcThreadAttribute(list, 0, PROC_THREAD_ATTRIBUTE_HANDLE_LIST, (void *)handles,
                                  count * sizeof handles[0], NULL, NULL) != 0 &&
        UpdateProcThreadAttribute(list, 0, PROC_THREAD_ATTRIBUTE_JOB_LIST, (void *)&process->job,
                                  sizeof process->job, NULL, NULL) != 0 &&
        (process->account.token == NULL
             ? CreateProcessW(NULL, line, NULL, NULL, TRUE, flags, environment, folder, &start.StartupInfo,
                              &created)
             : CreateProcessAsUserW(process->account.token, NULL, line, NULL, NULL, TRUE, flags, environment,
                                    folder, &start.StartupInfo, &created)) != 0;
    const DWORD error = GetLastError();
    DeleteProcThreadAttributeList(list);
    SetLastError(error);
    if (good) {
        (void)CloseHandle(created.hThread); /* The process continues without this handle. */
        process->process = created.hProcess;
    }
    return good;
}

static bool open_streams(struct alr_process *process, bool self, HANDLE *handles)
{
    bool good = true;
    for (size_t i = 0; i < HANDLES; i++) {
        const bool input = i == ALR_PROCESS_STDIN;
        struct alr_io *io = self && i != ALR_PROCESS_STDERR ? alr_windows_pipe_to_self(input, &handles[i])
                                                            : alr_windows_pipe(input, &handles[i]);
        good = good && io != NULL;
        if (i < ALR_PROCESS_STREAMS) {
            process->streams[i] = io;
        } else {
            process->report = io;
        }
    }
    process->job = CreateJobObjectW(NULL, NULL);
    /* If the Target Tool ends without a warning, Windows stops the command. */
    return good && process->job != NULL && set_job_limits(process->job, JOB_OBJECT_LIMIT_KILL_ON_JOB_CLOSE);
}

/* For a process that stays: the folder would be in use, so that nobody could delete it. */
static bool system_folder(wchar_t *wide)
{
    const UINT length = GetSystemDirectoryW(wide, ALR_MAX_PATH_BYTES);
    return length > 0 && length < ALR_MAX_PATH_BYTES;
}

/* This program again. It needs no launcher, so nobody writes a report. */
static bool build_self_line(struct alr_process *process, const struct alr_process_options *options,
                            const wchar_t *self, wchar_t *line)
{
    char program[ALR_MAX_PATH_BYTES];
    alr_io_close(process->report);
    process->report = NULL;
    return (alr_windows_narrow(self, program, sizeof program) && alr_windows_line(program, options->arguments, line)) ||
           fail(process, "The path of the program is not correct.");
}

static bool start(struct alr_process *process, const struct alr_process_options *options, HANDLE *handles)
{
    static wchar_t line[ALR_MAX_COMMAND_LINE_CHARS];
    wchar_t self[ALR_MAX_PATH_BYTES];
    wchar_t folder[ALR_MAX_PATH_BYTES];
    const DWORD length = GetModuleFileNameW(NULL, self, ALR_MAX_PATH_BYTES);
    if (!open_streams(process, options->self, handles) || length == 0 || length >= ALR_MAX_PATH_BYTES) {
        return fail(process, "The Target has no more resources.");
    }
    if (!(options->self ? build_self_line(process, options, self, line)
                        : build_line(process, options, self, handles[ALR_PROCESS_STREAMS], line))) {
        return false;
    }
    /* Without this call, the account has no token, and that is the account of this process. */
    if (!options->own_account &&
        !alr_windows_account_open(&process->account, process->error, sizeof process->error)) {
        return false;
    }
    wchar_t *environment = build_environment(options->environment, &process->account);
    if (environment == NULL) {
        return fail(process, "The environment variables are too long or not correct.");
    }
    if (!(options->self ? system_folder(folder) : find_folder(options->folder, &process->account, folder))) {
        return fail(process, "The path of the working folder is too long or not correct.");
    }
    if (!create(process, line, environment, folder, handles, options->self ? ALR_PROCESS_STREAMS : HANDLES)) {
        const DWORD error = GetLastError();
        const char *text = error == ERROR_DIRECTORY ? "The working folder cannot be used: It was not found"
                                                    : "Windows cannot start the process";
        /* A text that is too long is cut. */
        (void)snprintf(process->error, sizeof process->error, "%s (error %lu). %s", text, error,
                       options->folder == NULL ? "" : options->folder);
        return false;
    }
    /* Without this, only the time limit of the event loop would find the end. */
    if (!RegisterWaitForSingleObject(&process->waiter, process->process, on_end, NULL, INFINITE,
                                     WT_EXECUTEONLYONCE)) {
        process->waiter = NULL;
    }
    return true;
}

struct alr_process *alr_process_start(const struct alr_process_options *options)
{
    assert(options != NULL && options->environment != NULL);
    assert(options->command != NULL || (options->arguments != NULL && options->arguments[0] != NULL));
    struct alr_process *process = NULL;
    HANDLE handles[HANDLES] = {INVALID_HANDLE_VALUE, INVALID_HANDLE_VALUE, INVALID_HANDLE_VALUE,
                               INVALID_HANDLE_VALUE};
    for (size_t i = 0; i < ALR_MAX_REQUESTS && process == NULL; i++) {
        process = processes[i].used ? NULL : &processes[i];
    }
    if (process == NULL) {
        return NULL;
    }
    *process = (struct alr_process){.used = true};
    if (options->root) {
        (void)fail(process, "Windows has no root. --root is only for a Linux Target."); /* As below. */
    } else {
        (void)start(process, options, handles); /* alr_process_state reports an error. */
    }
    for (size_t i = 0; i < HANDLES; i++) {
        if (handles[i] != INVALID_HANDLE_VALUE) {
            (void)CloseHandle(handles[i]); /* The new process has its own copy. */
        }
    }
    return process;
}

struct alr_io *alr_process_io(const struct alr_process *process, enum alr_process_stream stream)
{
    assert(process != NULL && process->used && stream < ALR_PROCESS_STREAMS);
    return process->process == NULL ? NULL : process->streams[stream];
}

void alr_process_close_io(struct alr_process *process, enum alr_process_stream stream)
{
    assert(process != NULL && process->used && stream < ALR_PROCESS_STREAMS);
    if (process->streams[stream] != NULL) {
        alr_io_close(process->streams[stream]);
        process->streams[stream] = NULL;
    }
}

/* Returns false until the launcher told if the command started. */
static bool read_report(struct alr_process *process)
{
    union {
        uint8_t bytes[sizeof(DWORD)];
        DWORD error;
    } report;
    size_t size = 0;
    if (process->report == NULL) {
        return true;
    }
    const enum alr_io_status status = alr_io_read(process->report, report.bytes, sizeof report, &size);
    if (status == ALR_IO_WAIT) {
        return false;
    }
    alr_io_close(process->report);
    process->report = NULL;
    if (status != ALR_IO_OK || size != sizeof report) {
        (void)fail(process, "The process ended before the command started."); /* The state shows it. */
    } else if (report.error != 0) {
        explain(process, report.error);
    }
    return true;
}

enum alr_process_state alr_process_state(struct alr_process *process, uint32_t *code)
{
    assert(process != NULL && process->used && code != NULL);
    DWORD value = 0;
    if (process->process == NULL) {
        return ALR_PROCESS_FAILED;
    }
    if (!read_report(process)) {
        return ALR_PROCESS_STARTS;
    }
    if (process->error[0] != '\0') {
        return ALR_PROCESS_FAILED;
    }
    if (WaitForSingleObject(process->process, 0) != WAIT_OBJECT_0 ||
        !GetExitCodeProcess(process->process, &value)) {
        return ALR_PROCESS_RUNS;
    }
    *code = value;
    return ALR_PROCESS_ENDED;
}

const char *alr_process_error(const struct alr_process *process)
{
    assert(process != NULL && process->used);
    return process->error;
}

void alr_process_kill(struct alr_process *process)
{
    assert(process != NULL && process->used);
    if (process->job != NULL) {
        (void)TerminateJobObject(process->job, 1); /* If it fails, the end of the job handle does it. */
    }
    process->killed = true;
}

void alr_process_close(struct alr_process *process)
{
    assert(process != NULL && process->used);
    for (size_t i = 0; i < ALR_PROCESS_STREAMS; i++) {
        alr_process_close_io(process, (enum alr_process_stream)i);
    }
    if (process->report != NULL) {
        alr_io_close(process->report);
    }
    if (process->waiter != NULL) {
        (void)UnregisterWaitEx(process->waiter, INVALID_HANDLE_VALUE); /* It waits for on_end. */
    }
    if (process->process != NULL) {
        (void)CloseHandle(process->process); /* The process does not need it. */
    }
    if (process->job != NULL) {
        if (!process->killed) {
            (void)set_job_limits(process->job, 0); /* If it fails, the background processes stop. */
        }
        (void)CloseHandle(process->job); /* All its processes ended, or this stops them. */
    }
    alr_windows_account_close(&process->account);
    *process = (struct alr_process){.used = false};
}

/* A separate process. */

/* <handles>: the input, then the output. The new process gets only these. */
static bool create_separate(wchar_t *line, HANDLE *handles)
{
    static _Alignas(16) BYTE memory[ATTRIBUTE_BYTES];
    LPPROC_THREAD_ATTRIBUTE_LIST list = (LPPROC_THREAD_ATTRIBUTE_LIST)(void *)memory;
    SIZE_T size = sizeof memory;
    wchar_t folder[ALR_MAX_PATH_BYTES];
    STARTUPINFOEXW start = {.StartupInfo = {.cb = sizeof start,
                                            .dwFlags = STARTF_USESTDHANDLES,
                                            .hStdInput = handles[0],
                                            .hStdOutput = handles[1],
                                            .hStdError = handles[0]},
                            .lpAttributeList = list};
    PROCESS_INFORMATION created = {0};
    /* The current folder would stay in use, so that nobody could delete it. */
    const UINT length = GetSystemDirectoryW(folder, ALR_MAX_PATH_BYTES);
    if (length == 0 || length >= ALR_MAX_PATH_BYTES || !InitializeProcThreadAttributeList(list, 1, 0, &size)) {
        return false;
    }
    const DWORD flags = CREATE_NO_WINDOW | CREATE_NEW_PROCESS_GROUP | EXTENDED_STARTUPINFO_PRESENT;
    /* This process can be in a job object that stops all its processes. Not each one permits an exit. */
    const bool good =
        UpdateProcThreadAttribute(list, 0, PROC_THREAD_ATTRIBUTE_HANDLE_LIST, (void *)handles,
                                  2 * sizeof handles[0], NULL, NULL) != 0 &&
        (CreateProcessW(NULL, line, NULL, NULL, TRUE, flags | CREATE_BREAKAWAY_FROM_JOB, NULL, folder,
                        &start.StartupInfo, &created) != 0 ||
         CreateProcessW(NULL, line, NULL, NULL, TRUE, flags, NULL, folder, &start.StartupInfo, &created) != 0);
    DeleteProcThreadAttributeList(list);
    if (good) {
        (void)CloseHandle(created.hThread); /* The new process continues without these handles. */
        (void)CloseHandle(created.hProcess);
    }
    return good;
}

bool alr_windows_line(const char *program, const char *const *arguments, wchar_t *line)
{
    static struct text text;
    text.used = 0;
    text.full = false;
    put(&text, '"', 1);
    put_text(&text, program);
    put(&text, '"', 1);
    for (size_t i = 0; arguments[i] != NULL; i++) {
        put_argument(&text, arguments[i]);
    }
    return !text.full && alr_windows_wide(text.data, line, ALR_MAX_COMMAND_LINE_CHARS);
}

struct alr_io *alr_process_detach(const char *const *arguments)
{
    static wchar_t line[ALR_MAX_COMMAND_LINE_CHARS];
    wchar_t wide[ALR_MAX_PATH_BYTES];
    char self[ALR_MAX_PATH_BYTES];
    SECURITY_ATTRIBUTES inherit = {.nLength = sizeof inherit, .bInheritHandle = TRUE};
    const DWORD length = GetModuleFileNameW(NULL, wide, ALR_MAX_PATH_BYTES);
    if (length == 0 || length >= ALR_MAX_PATH_BYTES || !alr_windows_narrow(wide, self, sizeof self) ||
        !alr_windows_line(self, arguments, line)) {
        return NULL;
    }
    HANDLE handles[2] = {INVALID_HANDLE_VALUE, INVALID_HANDLE_VALUE};
    struct alr_io *io = alr_windows_pipe(false, &handles[1]);
    if (io == NULL) {
        return NULL;
    }
    handles[0] = CreateFileW(L"NUL", (DWORD)GENERIC_READ | (DWORD)GENERIC_WRITE,
                             FILE_SHARE_READ | FILE_SHARE_WRITE, &inherit, OPEN_EXISTING, 0, NULL);
    const bool good = handles[0] != INVALID_HANDLE_VALUE && create_separate(line, handles);
    for (size_t i = 0; i < 2; i++) {
        if (handles[i] != INVALID_HANDLE_VALUE) {
            (void)CloseHandle(handles[i]); /* The new process has its own copy. */
        }
    }
    if (!good) {
        alr_io_close(io);
        return NULL;
    }
    return io;
}

bool alr_process_report(const char *text)
{
    const DWORD size = (DWORD)strlen(text);
    DWORD written = 0;
    return WriteFile(GetStdHandle(STD_OUTPUT_HANDLE), text, size, &written, NULL) && written == size;
}

/* The launcher. */

/* Returns the handle of the report and the command line of the command. NULL: this is not a launcher. */
static wchar_t *read_launch_line(wchar_t *line, HANDLE *report)
{
    wchar_t *at = line[0] == L'"' ? wcschr(line + 1, L'"') : NULL;
    const size_t length = wcslen(LAUNCH_WORD);
    if (at == NULL || at[1] != L' ' || wcsncmp(at + 2, LAUNCH_WORD, length) != 0) {
        return NULL;
    }
    wchar_t *end = NULL;
    const unsigned long long number = wcstoull(at + 2 + length, &end, 10);
    if (number == 0 || *end != L' ') {
        return NULL;
    }
    *report = (HANDLE)(uintptr_t)number; /* NOLINT(performance-no-int-to-ptr): a handle is a number. */
    return end + 1;
}

/* Starts the command. A program in the working folder must not have priority over a program in PATH with the same
 * name. This variable tells it to Windows, and the command does not get it. */
static bool start_command(wchar_t *line, STARTUPINFOW *start, PROCESS_INFORMATION *process)
{
    wchar_t *environment = GetEnvironmentStringsW();
    if (environment == NULL) {
        return false;
    }
    const bool good = SetEnvironmentVariableW(L"NoDefaultCurrentDirectoryInExePath", L"1") != 0 &&
                      CreateProcessW(NULL, line, NULL, NULL, TRUE, CREATE_UNICODE_ENVIRONMENT, environment, NULL,
                                     start, process) != 0;
    const DWORD error = GetLastError();
    (void)FreeEnvironmentStringsW(environment); /* This process ends soon. */
    SetLastError(error);
    return good;
}

bool alr_process_launcher(int argc, char *const argv[], int *code)
{
    (void)argc; /* Windows gives the full command line with no change. */
    (void)argv;
    static const DWORD streams[] = {STD_INPUT_HANDLE, STD_OUTPUT_HANDLE, STD_ERROR_HANDLE};
    HANDLE report = NULL;
    wchar_t *line = read_launch_line(GetCommandLineW(), &report);
    if (line == NULL) {
        return false;
    }
    STARTUPINFOW start = {.cb = sizeof start, .dwFlags = STARTF_USESTDHANDLES};
    start.hStdInput = GetStdHandle(STD_INPUT_HANDLE);
    start.hStdOutput = GetStdHandle(STD_OUTPUT_HANDLE);
    start.hStdError = GetStdHandle(STD_ERROR_HANDLE);
    PROCESS_INFORMATION process = {0};
    DWORD value = 1;
    DWORD written = 0;
    /* Without UTF-8 the command still works. The command must not get the handle of the report. */
    (void)SetConsoleOutputCP(CP_UTF8);
    (void)SetConsoleCP(CP_UTF8);
    const bool good = SetHandleInformation(report, HANDLE_FLAG_INHERIT, 0) != 0 && start_command(line, &start, &process);
    const DWORD error = good ? 0 : GetLastError();
    (void)WriteFile(report, &error, sizeof error, &written, NULL); /* The end of the pipe is an error too. */
    (void)CloseHandle(report);
    /* A stream must end when the command closes it, not when this process ends. */
    for (size_t i = 0; i < sizeof streams / sizeof streams[0]; i++) {
        (void)CloseHandle(GetStdHandle(streams[i])); /* The command has its own copy. */
        (void)SetStdHandle(streams[i], NULL);
    }
    if (good && WaitForSingleObject(process.hProcess, INFINITE) == WAIT_OBJECT_0) {
        (void)GetExitCodeProcess(process.hProcess, &value); /* After an error the code is 1. */
    }
    *code = (int)value;
    return true;
}
