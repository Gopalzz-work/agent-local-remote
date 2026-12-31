#include "platform/files.h"

#include <stdio.h>
#include <string.h>

#include "common/limits.h"
#include "platform/copy.h"
#include "platform/platform.h"
#include "platform/windows_common.h"

enum { POLL_MS = 10 };

bool alr_path_join(const char *folder, const char *name, char *path, size_t size)
{
    const int length = snprintf(path, size, "%s\\%s", folder, name);
    return length > 0 && (size_t)length < size;
}

bool alr_path_absolute(const char *path)
{
    const bool share = path[0] == '\\' && path[1] == '\\';
    return share || (path[0] != '\0' && path[1] == ':' && (path[2] == '\\' || path[2] == '/'));
}

bool alr_files_installed(char *path, size_t size)
{
    alr_windows_share_with_system();
    return alr_copy_source("state", path, size);
}

bool alr_folder_create(const char *path)
{
    wchar_t wide[ALR_MAX_PATH_BYTES];
    SECURITY_ATTRIBUTES attributes;
    if (path[0] == '\0' || !alr_windows_wide(path, wide, ALR_MAX_PATH_BYTES) ||
        !alr_windows_private(&attributes)) {
        return false;
    }
    const size_t length = wcslen(wide);
    /* A failure is not important here: it occurs for a drive and for each folder that exists. */
    for (size_t i = 1; i <= length; i++) {
        const wchar_t separator = wide[i];
        if (separator == L'\\' || separator == L'/' || separator == L'\0') {
            wide[i] = L'\0';
            (void)CreateDirectoryW(wide, &attributes);
            wide[i] = separator;
        }
    }
    (void)LocalFree(attributes.lpSecurityDescriptor); /* It fails only for a wrong pointer. */
    const DWORD kind = GetFileAttributesW(wide);
    return kind != INVALID_FILE_ATTRIBUTES && (kind & FILE_ATTRIBUTE_DIRECTORY) != 0;
}

static bool read_all(HANDLE file, uint8_t *data, size_t size, size_t *done)
{
    LARGE_INTEGER length = {0};
    if (!GetFileSizeEx(file, &length) || length.QuadPart < 0 || (uint64_t)length.QuadPart > size) {
        return false;
    }
    DWORD part = 0;
    if (!ReadFile(file, data, (DWORD)length.QuadPart, &part, NULL)) {
        return false;
    }
    *done = part;
    return part == (DWORD)length.QuadPart;
}

enum alr_file_status alr_file_read(const char *path, uint8_t *data, size_t size, size_t *done)
{
    wchar_t wide[ALR_MAX_PATH_BYTES];
    *done = 0;
    if (size > MAXDWORD || !alr_windows_wide(path, wide, ALR_MAX_PATH_BYTES)) {
        return ALR_FILE_FAILED;
    }
    HANDLE file = CreateFileW(wide, GENERIC_READ, FILE_SHARE_READ | FILE_SHARE_WRITE | FILE_SHARE_DELETE,
                                    NULL, OPEN_EXISTING, FILE_ATTRIBUTE_NORMAL, NULL);
    if (file == INVALID_HANDLE_VALUE) {
        const DWORD error = GetLastError();
        return error == ERROR_FILE_NOT_FOUND || error == ERROR_PATH_NOT_FOUND ? ALR_FILE_MISSING
                                                                             : ALR_FILE_FAILED;
    }
    const bool complete = read_all(file, data, size, done);
    (void)CloseHandle(file); /* Nothing was written, so no data can be lost. */
    return complete ? ALR_FILE_OK : ALR_FILE_FAILED;
}

static bool write_new(const wchar_t *path, const uint8_t *data, size_t size)
{
    SECURITY_ATTRIBUTES attributes;
    if (!alr_windows_private(&attributes)) {
        return false;
    }
    HANDLE file =
        CreateFileW(path, GENERIC_WRITE, 0, &attributes, CREATE_NEW, FILE_ATTRIBUTE_NORMAL, NULL);
    (void)LocalFree(attributes.lpSecurityDescriptor); /* It fails only for a wrong pointer. */
    if (file == INVALID_HANDLE_VALUE) {
        return false;
    }
    DWORD part = 0;
    const bool written = WriteFile(file, data, (DWORD)size, &part, NULL) && part == size &&
                         FlushFileBuffers(file);
    return CloseHandle(file) && written;
}

/* The last call failed because another program uses the file, and there is still time. A file that is not permitted gives
 * the same error, so the time is short. */
static bool try_again(uint64_t end)
{
    const DWORD error = GetLastError();
    if ((error != ERROR_SHARING_VIOLATION && error != ERROR_ACCESS_DENIED && error != ERROR_LOCK_VIOLATION &&
         error != ERROR_USER_MAPPED_FILE) ||
        alr_platform_now_ms() >= end) {
        return false;
    }
    Sleep(POLL_MS);
    return true;
}

static bool replace(const wchar_t *from, const wchar_t *to)
{
    const uint64_t end = alr_platform_now_ms() + ALR_STATE_FILE_MS;
    bool done = false;
    do {
        done = MoveFileExW(from, to, MOVEFILE_REPLACE_EXISTING | MOVEFILE_WRITE_THROUGH) != 0;
    } while (!done && try_again(end));
    return done;
}

bool alr_file_write(const char *path, const uint8_t *data, size_t size)
{
    char temporary[ALR_MAX_PATH_BYTES];
    wchar_t wide[ALR_MAX_PATH_BYTES];
    wchar_t wide_temporary[ALR_MAX_PATH_BYTES];
    const int length = snprintf(temporary, sizeof temporary, "%s.new", path);
    if (length <= 0 || (size_t)length >= sizeof temporary || size > MAXDWORD ||
        !alr_windows_wide(path, wide, ALR_MAX_PATH_BYTES) ||
        !alr_windows_wide(temporary, wide_temporary, ALR_MAX_PATH_BYTES) || !alr_file_remove(temporary)) {
        return false;
    }
    if (!write_new(wide_temporary, data, size) ||
        !replace(wide_temporary, wide)) {
        (void)alr_file_remove(temporary); /* The write already failed, and the caller reports it. */
        return false;
    }
    return true;
}

bool alr_file_remove(const char *path)
{
    wchar_t wide[ALR_MAX_PATH_BYTES];
    if (!alr_windows_wide(path, wide, ALR_MAX_PATH_BYTES)) {
        return false;
    }
    const uint64_t end = alr_platform_now_ms() + ALR_STATE_FILE_MS;
    bool done = false;
    do {
        done = DeleteFileW(wide) || GetLastError() == ERROR_FILE_NOT_FOUND;
    } while (!done && try_again(end));
    return done;
}

bool alr_file_lock(const char *path, uint32_t wait_ms, struct alr_lock *lock)
{
    wchar_t wide[ALR_MAX_PATH_BYTES];
    lock->descriptor = -1;
    lock->handle = NULL;
    if (!alr_windows_wide(path, wide, ALR_MAX_PATH_BYTES)) {
        return false;
    }
    const uint64_t end = alr_platform_now_ms() + wait_ms;
    /* An open file that nobody can share is the lock. */
    HANDLE file = CreateFileW(wide, GENERIC_WRITE, 0, NULL, OPEN_ALWAYS, FILE_ATTRIBUTE_NORMAL, NULL);
    while (file == INVALID_HANDLE_VALUE) {
        if (GetLastError() != ERROR_SHARING_VIOLATION || alr_platform_now_ms() >= end) {
            return false;
        }
        Sleep(POLL_MS);
        file = CreateFileW(wide, GENERIC_WRITE, 0, NULL, OPEN_ALWAYS, FILE_ATTRIBUTE_NORMAL, NULL);
    }
    lock->handle = file;
    return true;
}

void alr_file_unlock(struct alr_lock *lock)
{
    if (lock->handle != NULL) {
        (void)CloseHandle(lock->handle); /* It also ends the lock, and the file has no data. */
        lock->handle = NULL;
    }
}
