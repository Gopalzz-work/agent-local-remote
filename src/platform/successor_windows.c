#include "platform/successor.h"

#include <assert.h>
#include <io.h>
#include <stdio.h>
#include <wchar.h>

#include "platform/windows_common.h"

enum { ATTRIBUTE_BYTES = 128, STREAMS = 3 };

/* For the thread of the service manager. See alr_windows_end_successor. */
static HANDLE current_group;

/* The end of this process closes the group, and Windows then ends the successor. Its own processes, for example
 * the holder of a Job, are not in the group. */
static HANDLE new_group(void)
{
    HANDLE group = CreateJobObjectW(NULL, NULL);
    JOBOBJECT_EXTENDED_LIMIT_INFORMATION limits = {
        .BasicLimitInformation = {.LimitFlags = JOB_OBJECT_LIMIT_KILL_ON_JOB_CLOSE | JOB_OBJECT_LIMIT_BREAKAWAY_OK |
                                                JOB_OBJECT_LIMIT_SILENT_BREAKAWAY_OK}};
    if (group != NULL &&
        !SetInformationJobObject(group, JobObjectExtendedLimitInformation, &limits, sizeof limits)) {
        (void)CloseHandle(group); /* It has no process. */
        return NULL;
    }
    return group;
}

/* <streams>: the input, the output and the errors. The new process gets only these. It does not run yet. */
static bool create(wchar_t *line, HANDLE *streams, PROCESS_INFORMATION *created)
{
    static _Alignas(16) BYTE memory[ATTRIBUTE_BYTES];
    LPPROC_THREAD_ATTRIBUTE_LIST list = (LPPROC_THREAD_ATTRIBUTE_LIST)(void *)memory;
    SIZE_T size = sizeof memory;
    wchar_t folder[ALR_MAX_PATH_BYTES];
    STARTUPINFOEXW start = {.StartupInfo = {.cb = sizeof start,
                                            .dwFlags = STARTF_USESTDHANDLES,
                                            .hStdInput = streams[0],
                                            .hStdOutput = streams[1],
                                            .hStdError = streams[2]},
                            .lpAttributeList = list};
    const UINT length = GetSystemDirectoryW(folder, ALR_MAX_PATH_BYTES);
    if (length == 0 || length >= ALR_MAX_PATH_BYTES || !InitializeProcThreadAttributeList(list, 1, 0, &size)) {
        return false;
    }
    const bool good =
        UpdateProcThreadAttribute(list, 0, PROC_THREAD_ATTRIBUTE_HANDLE_LIST, (void *)streams,
                                  STREAMS * sizeof streams[0], NULL, NULL) != 0 &&
        CreateProcessW(NULL, line, NULL, NULL, TRUE,
                       CREATE_NO_WINDOW | CREATE_NEW_PROCESS_GROUP | CREATE_SUSPENDED | EXTENDED_STARTUPINFO_PRESENT,
                       NULL, folder, &start.StartupInfo, created) != 0;
    DeleteProcThreadAttributeList(list);
    return good;
}

static bool start_in_group(struct alr_successor *successor, wchar_t *line, HANDLE *streams)
{
    PROCESS_INFORMATION created = {0};
    HANDLE group = new_group();
    if (group == NULL) {
        return false;
    }
    if (!create(line, streams, &created)) {
        (void)CloseHandle(group); /* It has no process. */
        return false;
    }
    const bool good = AssignProcessToJobObject(group, created.hProcess) && ResumeThread(created.hThread) != (DWORD)-1;
    (void)CloseHandle(created.hThread); /* The process continues without this handle. */
    if (!good) {
        (void)TerminateProcess(created.hProcess, 1); /* It did not run. */
        (void)CloseHandle(created.hProcess);
        (void)CloseHandle(group);
        return false;
    }
    successor->process = created.hProcess;
    successor->group = group;
    current_group = group;
    return true;
}

static HANDLE own_errors(void)
{
    const intptr_t errors = _get_osfhandle(_fileno(stderr));
    HANDLE copy = NULL;
    /* NOLINTNEXTLINE(performance-no-int-to-ptr): the C runtime gives a handle as a number. */
    if (errors == -1 || errors == -2 || !DuplicateHandle(GetCurrentProcess(), (HANDLE)errors, GetCurrentProcess(), &copy, 0, TRUE, DUPLICATE_SAME_ACCESS)) {
        return NULL;
    }
    return copy;
}

static HANDLE no_stream(DWORD access)
{
    SECURITY_ATTRIBUTES inherit = {.nLength = sizeof inherit, .bInheritHandle = TRUE};
    HANDLE null = CreateFileW(L"NUL", access, FILE_SHARE_READ | FILE_SHARE_WRITE, &inherit, OPEN_EXISTING, 0, NULL);
    return null == INVALID_HANDLE_VALUE ? NULL : null;
}

static void close_all(HANDLE *streams)
{
    for (size_t i = 0; i < STREAMS; i++) {
        if (streams[i] != NULL) {
            (void)CloseHandle(streams[i]); /* The new process has its own copy. */
        }
    }
}

bool alr_successor_start(struct alr_successor *successor, const char *program, const char *const *arguments)
{
    static wchar_t line[ALR_MAX_COMMAND_LINE_CHARS];
    SECURITY_ATTRIBUTES inherit = {.nLength = sizeof inherit, .bInheritHandle = TRUE};
    HANDLE streams[STREAMS] = {NULL};
    HANDLE output = NULL;
    *successor = (struct alr_successor){.descriptor = -1};
    if (!alr_windows_line(program, arguments, line) || !CreatePipe(&output, &streams[1], &inherit, 0)) {
        return false;
    }
    streams[0] = no_stream(GENERIC_READ);
    streams[2] = own_errors();
    if (streams[2] == NULL) {
        streams[2] = no_stream(GENERIC_WRITE);
    }
    successor->running = streams[0] != NULL && streams[2] != NULL &&
                         SetHandleInformation(output, HANDLE_FLAG_INHERIT, 0) != 0 &&
                         start_in_group(successor, line, streams);
    close_all(streams);
    if (successor->running) {
        successor->output = output;
    } else {
        (void)CloseHandle(output); /* It was never in use. */
    }
    return successor->running;
}

size_t alr_successor_read(struct alr_successor *successor, char *data, size_t size)
{
    DWORD here = 0;
    DWORD done = 0;
    if (successor->output == NULL || !PeekNamedPipe(successor->output, NULL, 0, NULL, &here, NULL) || here == 0) {
        return 0;
    }
    const DWORD wanted = here < size ? here : (DWORD)size;
    return ReadFile(successor->output, data, wanted, &done, NULL) ? done : 0;
}

bool alr_successor_ended(struct alr_successor *successor, uint32_t wait_ms, uint32_t *code)
{
    _Static_assert(ALR_SUCCESSOR_FOREVER == INFINITE, "The wait would have a limit.");
    assert(successor->running);
    DWORD value = 1;
    if (WaitForSingleObject(successor->process, wait_ms) == WAIT_TIMEOUT) {
        return false;
    }
    (void)GetExitCodeProcess(successor->process, &value); /* After an error, the code is 1. */
    *code = value;
    (void)alr_successor_line(successor); /* It keeps the line for the caller. */
    current_group = NULL;
    (void)CloseHandle(successor->process); /* The process is over. */
    (void)CloseHandle(successor->group);
    (void)CloseHandle(successor->output);
    successor->output = NULL;
    successor->running = false;
    return true;
}

void alr_successor_stop(struct alr_successor *successor)
{
    uint32_t code = 0;
    if (!successor->running) {
        return;
    }
    (void)TerminateJobObject(successor->group, 1); /* It can be over already. */
    (void)alr_successor_ended(successor, ALR_SUCCESSOR_FOREVER, &code); /* It always ends now. */
}

void alr_windows_end_successor(void)
{
    HANDLE group = current_group;
    if (group != NULL) {
        (void)TerminateJobObject(group, 1); /* The end of this process ends it too, but later. */
    }
}
