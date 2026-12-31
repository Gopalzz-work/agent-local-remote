#include "platform/platform.h"

#include <fcntl.h>
#include <io.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <wchar.h>

#include "platform/windows_common.h"

#include <aclapi.h>
#include <sddl.h>
#include <shellapi.h>

#include "platform/files.h"

/* A user SID as text has less than 190 characters, and the text for the rights can have two. */
enum { COMMAND_CHARS = 2 * ALR_MAX_PATH_BYTES, SDDL_CHARS = 512 };

bool alr_windows_wide(const char *text, wchar_t *wide, size_t count)
{
    return count <= INT_MAX &&
           MultiByteToWideChar(CP_UTF8, MB_ERR_INVALID_CHARS, text, -1, wide, (int)count) > 0;
}

bool alr_windows_narrow(const wchar_t *wide, char *text, size_t size)
{
    return size <= INT_MAX && WideCharToMultiByte(CP_UTF8, WC_ERR_INVALID_CHARS, wide, -1, text,
                                                  (int)size, NULL, NULL) > 0;
}

void alr_windows_text(const wchar_t *wide, char *text, size_t size)
{
    /* One UTF-16 unit has 3 bytes at most in UTF-8. So a text of this length always fits. */
    const size_t limit = (size - 1) / 3;
    size_t length = wcslen(wide);
    if (length > limit && WideCharToMultiByte(CP_UTF8, 0, wide, -1, text, (int)size, NULL, NULL) == 0) {
        length = limit;
        if (length > 0 && IS_HIGH_SURROGATE(wide[length - 1])) {
            length--;
        }
    }
    const int written =
        length == 0 ? 0 : WideCharToMultiByte(CP_UTF8, 0, wide, (int)length, text, (int)size - 1, NULL, NULL);
    text[written < 0 ? 0 : written] = '\0';
}

HANDLE alr_windows_new_group(DWORD more)
{
    JOBOBJECT_EXTENDED_LIMIT_INFORMATION limits = {
        .BasicLimitInformation = {.LimitFlags = JOB_OBJECT_LIMIT_KILL_ON_JOB_CLOSE | more}};
    HANDLE group = CreateJobObjectW(NULL, NULL);
    if (group != NULL &&
        !SetInformationJobObject(group, JobObjectExtendedLimitInformation, &limits, sizeof limits)) {
        (void)CloseHandle(group); /* It has no process, and the caller reports the error. */
        return NULL;
    }
    return group;
}

static bool token_user(HANDLE token, union alr_token_user *result)
{
    DWORD size = 0;
    return GetTokenInformation(token, TokenUser, result, sizeof *result, &size) != 0;
}

static bool process_user(union alr_token_user *result)
{
    HANDLE token = NULL;
    if (!OpenProcessToken(GetCurrentProcess(), TOKEN_QUERY, &token)) {
        return false;
    }
    const bool known = token_user(token, result);
    (void)CloseHandle(token); /* The handle was only for reading. */
    return known;
}

bool alr_windows_same_user(HANDLE token)
{
    union alr_token_user self;
    union alr_token_user other;
    return process_user(&self) && token_user(token, &other) &&
           EqualSid(self.user.User.Sid, other.user.User.Sid) != 0;
}

bool alr_windows_own_object(HANDLE object)
{
    union alr_token_user self;
    PSID owner = NULL;
    PSECURITY_DESCRIPTOR descriptor = NULL;
    if (!process_user(&self) || GetSecurityInfo(object, SE_KERNEL_OBJECT, OWNER_SECURITY_INFORMATION, &owner, NULL,
                                                NULL, NULL, &descriptor) != ERROR_SUCCESS) {
        return false;
    }
    const bool own = owner != NULL && EqualSid(self.user.User.Sid, owner) != 0;
    (void)LocalFree(descriptor); /* It fails only for a wrong pointer. */
    return own;
}

static bool shared_with_system;

void alr_windows_share_with_system(void)
{
    shared_with_system = true;
}

static bool private_access(SECURITY_ATTRIBUTES *attributes, bool with_owner)
{
    union alr_token_user self;
    wchar_t *sid = NULL;
    if (!process_user(&self) || !ConvertSidToStringSidW(self.user.User.Sid, &sid)) {
        return false;
    }
    /* P: no rights from the folder above. OICI: files in a new folder get the same rights. */
    wchar_t text[SDDL_CHARS];
    const bool shared = shared_with_system || IsWellKnownSid(self.user.User.Sid, WinLocalSystemSid) != 0;
    const wchar_t *mark = with_owner ? L"O:" : L"";
    const wchar_t *owner = with_owner ? sid : L"";
    const int length = shared ? swprintf(text, SDDL_CHARS, L"%ls%lsD:P(A;OICI;GA;;;SY)(A;OICI;GA;;;BA)", mark, owner)
                              : swprintf(text, SDDL_CHARS, L"%ls%lsD:P(A;OICI;GA;;;%ls)", mark, owner, sid);
    (void)LocalFree(sid); /* It fails only for a wrong pointer. */
    *attributes = (SECURITY_ATTRIBUTES){.nLength = sizeof *attributes, .bInheritHandle = FALSE};
    return length > 0 &&
           ConvertStringSecurityDescriptorToSecurityDescriptorW(
               text, SDDL_REVISION_1, &attributes->lpSecurityDescriptor, NULL) != 0;
}

bool alr_windows_private(SECURITY_ATTRIBUTES *attributes)
{
    return private_access(attributes, false);
}

bool alr_windows_private_pipe(SECURITY_ATTRIBUTES *attributes)
{
    return private_access(attributes, true);
}

/* The normal arguments of main have the code page of the system, which cannot hold each name. */
static bool read_arguments(struct alr_arguments *arguments)
{
    static char text[ALR_MAX_ARGUMENT_BYTES];
    static const char *values[ALR_MAX_ARGUMENTS + 1];
    int count = 0;
    wchar_t **wide = CommandLineToArgvW(GetCommandLineW(), &count);
    if (wide == NULL) {
        return false;
    }
    bool complete = count > 0 && count <= (int)ALR_MAX_ARGUMENTS;
    size_t used = 0;
    for (int i = 0; complete && i < count; i++) {
        complete = used < sizeof text && alr_windows_narrow(wide[i], text + used, sizeof text - used);
        if (complete) {
            values[i] = text + used;
            used += strlen(text + used) + 1;
        }
    }
    (void)LocalFree((void *)wide); /* It fails only for a wrong pointer. */
    arguments->count = count;
    arguments->values = values;
    return complete;
}

/* A service has no standard streams. Without a stream, each output would be an error. */
static bool open_stream(FILE *stream)
{
    return _fileno(stream) >= 0 || _wfreopen(L"NUL", L"wb", stream) != NULL;
}

bool alr_platform_start(int argc, char *const argv[], struct alr_arguments *arguments)
{
    (void)argc;
    (void)argv;
    /* Text mode changes each LF to CR LF. */
    return open_stream(stdout) && open_stream(stderr) &&
           _setmode(_fileno(stdout), _O_BINARY) != -1 && _setmode(_fileno(stderr), _O_BINARY) != -1 &&
           read_arguments(arguments);
}

uint64_t alr_platform_now_ms(void)
{
    return GetTickCount64();
}

void alr_platform_sleep_ms(uint32_t time)
{
    Sleep(time);
}

bool alr_platform_environment(const char *name, char *value, size_t size)
{
    wchar_t wide_name[ALR_MAX_ADDRESS_BYTES];
    wchar_t wide_value[ALR_MAX_PATH_BYTES] = L"";
    value[0] = '\0';
    if (!alr_windows_wide(name, wide_name, ALR_MAX_ADDRESS_BYTES)) {
        return false;
    }
    const DWORD length = GetEnvironmentVariableW(wide_name, wide_value, ALR_MAX_PATH_BYTES);
    return length < ALR_MAX_PATH_BYTES && alr_windows_narrow(wide_value, value, size);
}

bool alr_platform_own_program(char *path, size_t size)
{
    wchar_t wide[ALR_MAX_PATH_BYTES];
    const DWORD length = GetModuleFileNameW(NULL, wide, ALR_MAX_PATH_BYTES);
    return length > 0 && length < ALR_MAX_PATH_BYTES && alr_windows_narrow(wide, path, size);
}

bool alr_platform_current_folder(char *path, size_t size)
{
    wchar_t wide[ALR_MAX_PATH_BYTES];
    const DWORD length = GetCurrentDirectoryW(ALR_MAX_PATH_BYTES, wide);
    return length > 0 && length < ALR_MAX_PATH_BYTES && alr_windows_narrow(wide, path, size);
}

bool alr_platform_find_bun(char *path, size_t size)
{
    static wchar_t folders[ALR_MAX_COMMAND_LINE_CHARS];
    wchar_t wide[ALR_MAX_PATH_BYTES];
    char home[ALR_MAX_PATH_BYTES];
    DWORD length = GetEnvironmentVariableW(L"PATH", folders, ALR_MAX_COMMAND_LINE_CHARS);
    if (length > 0 && length < ALR_MAX_COMMAND_LINE_CHARS) {
        /* With a list of folders, Windows searches only there. */
        length = SearchPathW(folders, L"bun.exe", NULL, ALR_MAX_PATH_BYTES, wide, NULL);
        if (length > 0 && length < ALR_MAX_PATH_BYTES) {
            return alr_windows_narrow(wide, path, size);
        }
    }
    return alr_platform_environment("USERPROFILE", home, sizeof home) && home[0] != '\0' &&
           alr_path_join(home, ".bun\\bin\\bun.exe", path, size) && alr_windows_wide(path, wide, ALR_MAX_PATH_BYTES) &&
           GetFileAttributesW(wide) != INVALID_FILE_ATTRIBUTES;
}

uint32_t alr_platform_process_id(void)
{
    return GetCurrentProcessId();
}

bool alr_platform_computer_name(char *name, size_t size)
{
    wchar_t wide[ALR_MAX_ADDRESS_BYTES];
    DWORD length = ALR_MAX_ADDRESS_BYTES;
    return GetComputerNameExW(ComputerNameDnsHostname, wide, &length) && alr_windows_narrow(wide, name, size);
}

bool alr_platform_user_folder(char *path, size_t size)
{
    char base[ALR_MAX_PATH_BYTES];
    return alr_platform_environment("LOCALAPPDATA", base, sizeof base) && base[0] != '\0' &&
           alr_path_join(base, "alr", path, size);
}

bool alr_platform_start_background(const char *program, const char *argument)
{
    wchar_t path[ALR_MAX_PATH_BYTES];
    wchar_t wide_program[ALR_MAX_ADDRESS_BYTES];
    wchar_t wide_argument[ALR_MAX_ADDRESS_BYTES];
    wchar_t command[COMMAND_CHARS];
    wchar_t folder[ALR_MAX_PATH_BYTES];
    const DWORD length = GetModuleFileNameW(NULL, path, ALR_MAX_PATH_BYTES);
    if (length == 0 || length >= ALR_MAX_PATH_BYTES ||
        !alr_windows_wide(program, wide_program, ALR_MAX_ADDRESS_BYTES) ||
        !alr_windows_wide(argument, wide_argument, ALR_MAX_ADDRESS_BYTES)) {
        return false;
    }
    wchar_t *name = wcsrchr(path, L'\\');
    if (name == NULL) {
        return false;
    }
    const size_t space = ALR_MAX_PATH_BYTES - (size_t)(name + 1 - path);
    if (swprintf(name + 1, space, L"%ls.exe", wide_program) < 0 ||
        swprintf(command, COMMAND_CHARS, L"\"%ls\" %ls", path, wide_argument) < 0) {
        return false;
    }
    /* The current folder would stay in use, so that nobody could delete it. */
    const UINT folder_length = GetSystemDirectoryW(folder, ALR_MAX_PATH_BYTES);
    if (folder_length == 0 || folder_length >= ALR_MAX_PATH_BYTES) {
        return false;
    }
    STARTUPINFOW start = {.cb = sizeof start};
    PROCESS_INFORMATION process = {0};
    const DWORD flags = CREATE_NO_WINDOW | CREATE_NEW_PROCESS_GROUP;
    /* The agent can run this program in a job object that stops all its processes at the end. Not each
     * job object permits an exit, so the second call stays in it. */
    if (!CreateProcessW(path, command, NULL, NULL, FALSE, flags | CREATE_BREAKAWAY_FROM_JOB, NULL, folder,
                        &start, &process) &&
        !CreateProcessW(path, command, NULL, NULL, FALSE, flags, NULL, folder, &start, &process)) {
        return false;
    }
    (void)CloseHandle(process.hThread);  /* The new process continues without these handles. */
    (void)CloseHandle(process.hProcess);
    return true;
}

bool alr_platform_errors_to_file(const char *path)
{
    wchar_t wide[ALR_MAX_PATH_BYTES];
    return alr_windows_wide(path, wide, ALR_MAX_PATH_BYTES) && _wfreopen(wide, L"wb", stderr) != NULL &&
           setvbuf(stderr, NULL, _IONBF, 0) == 0;
}
