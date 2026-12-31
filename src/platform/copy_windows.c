#include "platform/copy.h"

#include <stdio.h>
#include <wchar.h>

#include "platform/windows_common.h"

bool alr_copy_source(const char *name, char *path, size_t size)
{
    wchar_t wide[ALR_MAX_PATH_BYTES];
    char folder[ALR_MAX_PATH_BYTES];
    const DWORD length = GetModuleFileNameW(NULL, wide, ALR_MAX_PATH_BYTES);
    wchar_t *end = length == 0 || length >= ALR_MAX_PATH_BYTES ? NULL : wcsrchr(wide, L'\\');
    if (end == NULL) {
        return false;
    }
    *end = L'\0';
    return WideCharToMultiByte(CP_UTF8, WC_ERR_INVALID_CHARS, wide, -1, folder, (int)sizeof folder, NULL,
                               NULL) > 0 &&
           alr_path_join(folder, name, path, size);
}

bool alr_copy_exists(const char *path)
{
    wchar_t wide[ALR_MAX_PATH_BYTES];
    return alr_windows_wide(path, wide, ALR_MAX_PATH_BYTES) && GetFileAttributesW(wide) != INVALID_FILE_ATTRIBUTES;
}

bool alr_copy_folder(const char *path)
{
    wchar_t wide[ALR_MAX_PATH_BYTES];
    if (path[0] == '\0' || !alr_windows_wide(path, wide, ALR_MAX_PATH_BYTES)) {
        return false;
    }
    const size_t length = wcslen(wide);
    /* An error is normal here: it occurs for a drive and for each folder that exists. */
    for (size_t i = 1; i <= length; i++) {
        const wchar_t separator = wide[i];
        if (separator == L'\\' || separator == L'/' || separator == L'\0') {
            wide[i] = L'\0';
            (void)CreateDirectoryW(wide, NULL);
            wide[i] = separator;
        }
    }
    const DWORD kind = GetFileAttributesW(wide);
    return kind != INVALID_FILE_ATTRIBUTES && (kind & FILE_ATTRIBUTE_DIRECTORY) != 0;
}

enum alr_file_status alr_copy_file(const char *from, const char *to)
{
    char temporary[ALR_MAX_PATH_BYTES];
    wchar_t wide_from[ALR_MAX_PATH_BYTES];
    wchar_t wide_to[ALR_MAX_PATH_BYTES];
    wchar_t wide_temporary[ALR_MAX_PATH_BYTES];
    const int length = snprintf(temporary, sizeof temporary, "%s.new", to);
    if (length <= 0 || (size_t)length >= sizeof temporary ||
        !alr_windows_wide(from, wide_from, ALR_MAX_PATH_BYTES) ||
        !alr_windows_wide(to, wide_to, ALR_MAX_PATH_BYTES) ||
        !alr_windows_wide(temporary, wide_temporary, ALR_MAX_PATH_BYTES)) {
        return ALR_FILE_FAILED;
    }
    if (GetFileAttributesW(wide_from) == INVALID_FILE_ATTRIBUTES) {
        const DWORD error = GetLastError();
        return error == ERROR_FILE_NOT_FOUND || error == ERROR_PATH_NOT_FOUND ? ALR_FILE_MISSING
                                                                             : ALR_FILE_FAILED;
    }
    if (!CopyFileW(wide_from, wide_temporary, FALSE) ||
        !MoveFileExW(wide_temporary, wide_to, MOVEFILE_REPLACE_EXISTING | MOVEFILE_WRITE_THROUGH)) {
        (void)DeleteFileW(wide_temporary); /* The copy already failed, and the caller reports it. */
        return ALR_FILE_FAILED;
    }
    return ALR_FILE_OK;
}
