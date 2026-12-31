#include "platform/terminal_run.h"

#include <assert.h>
#include <io.h>
#include <stdint.h>
#include <string.h>

#include "platform/platform.h"
#include "platform/windows_common.h"
#include "platform/windows_terminal.h"

enum { PATHS_CHARS = 32768, LINE_CHARS = 8192, PART_BYTES = 512, LIST_BYTES = 256, STREAMS = 3 };

bool alr_windows_quoted_line(const char *const *arguments, wchar_t *line, size_t count)
{
    size_t used = 0;
    for (size_t i = 0; arguments[i] != NULL; i++) {
        wchar_t wide[ALR_MAX_PATH_BYTES];
        const size_t length = strlen(arguments[i]);
        if (strchr(arguments[i], '"') != NULL || (length > 0 && arguments[i][length - 1] == '\\') ||
            !alr_windows_wide(arguments[i], wide, ALR_MAX_PATH_BYTES)) {
            return false;
        }
        const int written = swprintf(line + used, count - used, L"%ls\"%ls\"", i == 0 ? L"" : L" ", wide);
        if (written < 0) {
            return false;
        }
        used += (size_t)written;
    }
    return used > 0;
}

/* Only the folders of PATH. CreateProcess alone would also use the current folder. */
static bool find(const char *program, wchar_t *path)
{
    static wchar_t paths[PATHS_CHARS];
    wchar_t name[ALR_MAX_ADDRESS_BYTES];
    const DWORD length = GetEnvironmentVariableW(L"PATH", paths, PATHS_CHARS);
    if (length == 0 || length >= PATHS_CHARS || !alr_windows_wide(program, name, ALR_MAX_ADDRESS_BYTES)) {
        return false;
    }
    const DWORD found = SearchPathW(paths, name, L".exe", ALR_MAX_PATH_BYTES, path, NULL);
    return found > 0 && found < ALR_MAX_PATH_BYTES;
}

bool alr_terminal_finds(const char *program)
{
    wchar_t path[ALR_MAX_PATH_BYTES];
    return find(program, path);
}

static bool is_test(void)
{
    char text[4];
    return alr_platform_environment("ALR_TEST_PASSWORD_INPUT", text, sizeof text) && strcmp(text, "1") == 0;
}

/* The window of this process, also if its standard streams are something else. A test has no window. */
static HANDLE open_terminal(const wchar_t *name)
{
    SECURITY_ATTRIBUTES inherit = {.nLength = sizeof inherit, .bInheritHandle = TRUE};
    return CreateFileW(is_test() ? L"NUL" : name, GENERIC_READ | GENERIC_WRITE,
                       FILE_SHARE_READ | FILE_SHARE_WRITE, &inherit, OPEN_EXISTING, 0, NULL);
}

static HANDLE open_input(FILE *file)
{
    HANDLE copy = INVALID_HANDLE_VALUE;
    if (file == NULL) {
        return open_terminal(L"CONIN$");
    }
    const LARGE_INTEGER start = {0};
    /* The Windows runtime gives a handle as a number. */
    HANDLE own = (HANDLE)_get_osfhandle(_fileno(file)); /* NOLINT(performance-no-int-to-ptr) */
    if (own == INVALID_HANDLE_VALUE || !SetFilePointerEx(own, start, NULL, FILE_BEGIN) ||
        !DuplicateHandle(GetCurrentProcess(), own, GetCurrentProcess(), &copy, 0, TRUE, DUPLICATE_SAME_ACCESS)) {
        return INVALID_HANDLE_VALUE;
    }
    return copy;
}

/* When this process ends, Windows closes the last handle of the group and stops the program. */
static HANDLE make_group(void)
{
    JOBOBJECT_EXTENDED_LIMIT_INFORMATION limits = {
        .BasicLimitInformation = {.LimitFlags = JOB_OBJECT_LIMIT_KILL_ON_JOB_CLOSE}};
    HANDLE group = CreateJobObjectW(NULL, NULL);
    if (group != NULL &&
        !SetInformationJobObject(group, JobObjectExtendedLimitInformation, &limits, sizeof limits)) {
        (void)CloseHandle(group); /* The caller reports the error. */
        return NULL;
    }
    return group;
}

/* The program gets only the three streams, and it is in the group before it runs. */
static HANDLE start(const wchar_t *path, wchar_t *line, HANDLE streams[STREAMS], HANDLE group)
{
    static union {
        void *align;
        uint8_t bytes[LIST_BYTES];
    } list;
    SIZE_T size = sizeof list;
    PROCESS_INFORMATION process = {0};
    LPPROC_THREAD_ATTRIBUTE_LIST attributes = (LPPROC_THREAD_ATTRIBUTE_LIST)(void *)&list;
    STARTUPINFOEXW info = {.StartupInfo = {.cb = sizeof info,
                                           .dwFlags = STARTF_USESTDHANDLES,
                                           .hStdInput = streams[0],
                                           .hStdOutput = streams[1],
                                           .hStdError = streams[2]},
                           .lpAttributeList = attributes};
    if (!InitializeProcThreadAttributeList(attributes, 1, 0, &size)) {
        return NULL;
    }
    /* In a test, a question must fail and not wait in a console that nobody sees. */
    const DWORD flags = CREATE_SUSPENDED | EXTENDED_STARTUPINFO_PRESENT | (is_test() ? DETACHED_PROCESS : 0U);
    bool started = UpdateProcThreadAttribute(attributes, 0, PROC_THREAD_ATTRIBUTE_HANDLE_LIST, (void *)streams,
                                             STREAMS * sizeof streams[0], NULL, NULL) &&
                   CreateProcessW(path, line, NULL, NULL, TRUE, flags, NULL, NULL,
                                  &info.StartupInfo, &process);
    DeleteProcThreadAttributeList(attributes);
    if (!started) {
        return NULL;
    }
    if (!AssignProcessToJobObject(group, process.hProcess) || ResumeThread(process.hThread) == (DWORD)-1) {
        (void)TerminateProcess(process.hProcess, 1); /* It did not run yet. */
        (void)CloseHandle(process.hProcess);
        process.hProcess = NULL;
    }
    (void)CloseHandle(process.hThread); /* The program continues without this handle. */
    return process.hProcess;
}

/* Reads to the end of stderr. */
static void read_errors(const struct alr_terminal_run *run, HANDLE terminal, HANDLE errors)
{
    char part[PART_BYTES];
    DWORD size = 0;
    while (ReadFile(errors, part, sizeof part, &size, NULL) && size > 0) {
        DWORD done = 0;
        (void)WriteFile(terminal, part, size, &done, NULL); /* If the window closed, this process ends. */
        alr_terminal_keep_line(run, part, size);
    }
}

static bool run_with(const struct alr_terminal_run *run, HANDLE input, HANDLE terminal, HANDLE group, int *code)
{
    wchar_t path[ALR_MAX_PATH_BYTES];
    static wchar_t line[LINE_CHARS];
    HANDLE errors = NULL;
    HANDLE streams[STREAMS] = {input, terminal, NULL};
    SECURITY_ATTRIBUTES inherit = {.nLength = sizeof inherit, .bInheritHandle = TRUE};
    if (!find(run->arguments[0], path) || !alr_windows_quoted_line(run->arguments, line, LINE_CHARS) ||
        !CreatePipe(&errors, &streams[2], &inherit, 0)) {
        return false;
    }
    HANDLE process = start(path, line, streams, group);
    (void)CloseHandle(streams[2]); /* Only the program writes there. */
    DWORD result = 1;
    if (process != NULL) {
        read_errors(run, terminal, errors);
        if (WaitForSingleObject(process, INFINITE) != WAIT_OBJECT_0 || !GetExitCodeProcess(process, &result)) {
            result = 1;
        }
        (void)CloseHandle(process); /* The handle was only for waiting. */
    }
    (void)CloseHandle(errors); /* It was only for reading. */
    *code = (int)result;
    return process != NULL;
}

bool alr_terminal_run(const struct alr_terminal_run *run, int *code)
{
    assert(run != NULL && run->arguments[0] != NULL && run->last_error_size > 2 && code != NULL);
    run->last_error[0] = '\0';
    HANDLE input = open_input(run->input);
    HANDLE terminal = open_terminal(L"CONOUT$");
    HANDLE group = make_group();
    const bool started = input != INVALID_HANDLE_VALUE && terminal != INVALID_HANDLE_VALUE && group != NULL &&
                         run_with(run, input, terminal, group, code);
    if (input != INVALID_HANDLE_VALUE) {
        (void)CloseHandle(input); /* The program ended, so nobody uses these handles. */
    }
    if (terminal != INVALID_HANDLE_VALUE) {
        (void)CloseHandle(terminal);
    }
    if (group != NULL) {
        (void)CloseHandle(group);
    }
    return started;
}
