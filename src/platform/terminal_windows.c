#include "platform/terminal.h"

#include <stdio.h>
#include <string.h>
#include <wchar.h>

#include "platform/platform.h"
#include "platform/windows_common.h"

enum { COMMAND_CHARS = 2 * ALR_MAX_PATH_BYTES, LIST_BYTES = 256, LINE_CHARS = 256, OTHER_CHARACTER = 0x7F };

static HANDLE input = INVALID_HANDLE_VALUE;
static HANDLE output = INVALID_HANDLE_VALUE;
static bool from_stdin;

static bool is_test(void)
{
    char text[4];
    return alr_platform_environment("ALR_TEST_PASSWORD_INPUT", text, sizeof text) && strcmp(text, "1") == 0;
}

static HANDLE open_console(const wchar_t *name)
{
    return CreateFileW(name, GENERIC_READ | GENERIC_WRITE, FILE_SHARE_READ | FILE_SHARE_WRITE, NULL,
                       OPEN_EXISTING, 0, NULL);
}

bool alr_terminal_open(void)
{
    from_stdin = is_test();
    if (from_stdin) {
        input = GetStdHandle(STD_INPUT_HANDLE);
        return input != NULL && input != INVALID_HANDLE_VALUE;
    }
    input = open_console(L"CONIN$");
    output = open_console(L"CONOUT$");
    if (input == INVALID_HANDLE_VALUE || output == INVALID_HANDLE_VALUE) {
        alr_terminal_close();
        return false;
    }
    return true;
}

void alr_terminal_close(void)
{
    if (!from_stdin && input != INVALID_HANDLE_VALUE) {
        (void)CloseHandle(input); /* The person already gave all answers. */
    }
    if (output != INVALID_HANDLE_VALUE) {
        (void)CloseHandle(output);
    }
    input = INVALID_HANDLE_VALUE;
    output = INVALID_HANDLE_VALUE;
}

void alr_terminal_tell(const char *text)
{
    wchar_t wide[ALR_MAX_PATH_BYTES];
    DWORD done = 0;
    if (!from_stdin && alr_windows_wide(text, wide, ALR_MAX_PATH_BYTES)) {
        /* If the window closed, the next question finds it. */
        (void)WriteConsoleW(output, wide, (DWORD)wcslen(wide), &done, NULL);
    }
}

/* One byte at a time, so that no other buffer gets the secret and the next line stays there. */
static bool read_stdin(char *line, size_t size)
{
    size_t used = 0;
    for (;;) {
        char next = '\0';
        DWORD done = 0;
        if (!ReadFile(input, &next, 1, &done, NULL) || done == 0) {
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

/* Reads to the end of the line. A character that is not ASCII becomes one that no password can have. */
static bool read_console(char *line, size_t size)
{
    wchar_t part[LINE_CHARS];
    size_t used = 0;
    bool more = true;
    while (more) {
        DWORD count = 0;
        if (!ReadConsoleW(input, part, LINE_CHARS, &count, NULL) || count == 0) {
            SecureZeroMemory(part, sizeof part);
            return false;
        }
        for (DWORD i = 0; more && i < count; i++) {
            more = part[i] != L'\n';
            if (more && part[i] != L'\r' && used < size - 1) {
                line[used] = part[i] < OTHER_CHARACTER ? (char)part[i] : (char)OTHER_CHARACTER;
                used++;
            }
        }
    }
    SecureZeroMemory(part, sizeof part);
    line[used] = '\0';
    return true;
}

bool alr_terminal_ask(const char *question, char *answer, size_t size)
{
    answer[0] = '\0';
    if (from_stdin) {
        return read_stdin(answer, size);
    }
    DWORD mode = 0;
    if (!GetConsoleMode(input, &mode) ||
        !SetConsoleMode(input, ENABLE_LINE_INPUT | ENABLE_PROCESSED_INPUT | ENABLE_EXTENDED_FLAGS)) {
        return false;
    }
    (void)FlushConsoleInputBuffer(input); /* Old keys are only a risk for the first try. */
    alr_terminal_tell(question); /* An answer that comes after the question is never lost. */
    const bool complete = read_console(answer, size);
    const bool restored = SetConsoleMode(input, mode) != 0;
    alr_terminal_tell("\n");
    return complete && restored;
}

/* A copy that the new process can inherit. NULL: the new process gets nothing. */
static HANDLE inheritable(DWORD name)
{
    HANDLE copy = NULL;
    HANDLE own = GetStdHandle(name);
    if (own == NULL || own == INVALID_HANDLE_VALUE ||
        !DuplicateHandle(GetCurrentProcess(), own, GetCurrentProcess(), &copy, 0, TRUE, DUPLICATE_SAME_ACCESS)) {
        return NULL;
    }
    return copy;
}

static bool make_command(const char *program, const char *command, const char *argument, wchar_t *path,
                         wchar_t *line)
{
    wchar_t wide_program[ALR_MAX_ADDRESS_BYTES];
    wchar_t wide_command[ALR_MAX_ADDRESS_BYTES];
    wchar_t wide_argument[ALR_MAX_ADDRESS_BYTES];
    const DWORD length = GetModuleFileNameW(NULL, path, ALR_MAX_PATH_BYTES);
    wchar_t *name = length == 0 || length >= ALR_MAX_PATH_BYTES ? NULL : wcsrchr(path, L'\\');
    if (name == NULL || strpbrk(argument, "\"\\") != NULL ||
        !alr_windows_wide(program, wide_program, ALR_MAX_ADDRESS_BYTES) ||
        !alr_windows_wide(command, wide_command, ALR_MAX_ADDRESS_BYTES) ||
        !alr_windows_wide(argument, wide_argument, ALR_MAX_ADDRESS_BYTES)) {
        return false;
    }
    const size_t space = ALR_MAX_PATH_BYTES - (size_t)(name + 1 - path);
    return swprintf(name + 1, space, L"%ls.exe", wide_program) >= 0 &&
           swprintf(line, COMMAND_CHARS, L"\"%ls\" %ls \"%ls\"", path, wide_command, wide_argument) >= 0;
}

/* The new process gets only the handles in the list. */
static HANDLE start(const wchar_t *path, wchar_t *line, HANDLE handles[2], DWORD count, STARTUPINFOEXW *info)
{
    static union {
        void *align;
        uint8_t bytes[LIST_BYTES];
    } list;
    SIZE_T size = sizeof list;
    PROCESS_INFORMATION process = {0};
    LPPROC_THREAD_ATTRIBUTE_LIST attributes = (LPPROC_THREAD_ATTRIBUTE_LIST)(void *)&list;
    if (count > 0) {
        if (!InitializeProcThreadAttributeList(attributes, 1, 0, &size)) {
            return NULL;
        }
        if (!UpdateProcThreadAttribute(attributes, 0, PROC_THREAD_ATTRIBUTE_HANDLE_LIST, (void *)handles,
                                       count * sizeof handles[0], NULL, NULL)) {
            DeleteProcThreadAttributeList(attributes);
            return NULL;
        }
        info->lpAttributeList = attributes;
    }
    const DWORD window = is_test() ? CREATE_NO_WINDOW : CREATE_NEW_CONSOLE;
    const BOOL started = CreateProcessW(path, line, NULL, NULL, count > 0, window | EXTENDED_STARTUPINFO_PRESENT,
                                        NULL, NULL, &info->StartupInfo, &process);
    if (count > 0) {
        DeleteProcThreadAttributeList(attributes);
    }
    if (!started) {
        return NULL;
    }
    (void)CloseHandle(process.hThread); /* The new process continues without this handle. */
    return process.hProcess;
}

static enum alr_window_status wait_for(HANDLE process, uint32_t wait_ms, int *code)
{
    DWORD result = 1;
    enum alr_window_status status = ALR_WINDOW_ENDED;
    if (WaitForSingleObject(process, wait_ms) != WAIT_OBJECT_0) {
        (void)TerminateProcess(process, 1); /* It fails only if the program ended now. */
        status = ALR_WINDOW_TIMEOUT;
    } else if (!GetExitCodeProcess(process, &result)) {
        result = 1;
    }
    *code = result == 0 ? 0 : 1;
    (void)CloseHandle(process); /* The handle was only for waiting. */
    return status;
}

enum alr_window_status alr_terminal_window(const char *program, const char *command, const char *argument,
                                           uint32_t wait_ms, int *code)
{
    wchar_t path[ALR_MAX_PATH_BYTES];
    wchar_t line[COMMAND_CHARS];
    wchar_t title[] = L"alr: Tools Password";
    if (!make_command(program, command, argument, path, line)) {
        return ALR_WINDOW_NOT_STARTED;
    }
    HANDLE errors = inheritable(STD_ERROR_HANDLE);
    HANDLE answers = is_test() ? inheritable(STD_INPUT_HANDLE) : NULL;
    HANDLE handles[2] = {NULL, NULL};
    DWORD count = 0;
    if (errors != NULL) {
        handles[count] = errors;
        count++;
    }
    if (answers != NULL) {
        handles[count] = answers;
        count++;
    }
    STARTUPINFOEXW info = {.StartupInfo = {.cb = sizeof info,
                                           .lpTitle = title,
                                           .dwFlags = STARTF_USESTDHANDLES,
                                           .hStdInput = answers,
                                           .hStdError = errors}};
    HANDLE process = start(path, line, handles, count, &info);
    for (DWORD i = 0; i < count; i++) {
        (void)CloseHandle(handles[i]); /* The new process has its own copy. */
    }
    return process == NULL ? ALR_WINDOW_NOT_STARTED : wait_for(process, wait_ms, code);
}
