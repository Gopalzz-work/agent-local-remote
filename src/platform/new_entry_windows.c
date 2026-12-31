#include "platform/new_entry.h"

#include <string.h>
#include <wchar.h>

#include "common/bytes.h"
#include "platform/disk_windows.h"

enum { DEVICE_CHARS = 8 };

static enum alr_entry_kind kind_of(DWORD attributes, DWORD tag)
{
    if ((attributes & FILE_ATTRIBUTE_REPARSE_POINT) != 0) {
        /* Links and junctions stand for another name. Cloud files and compressed files do not. */
        if (IsReparseTagNameSurrogate(tag)) {
            return ALR_ENTRY_LINK;
        }
    }
    return (attributes & FILE_ATTRIBUTE_DIRECTORY) != 0 ? ALR_ENTRY_FOLDER : ALR_ENTRY_FILE;
}

static bool is_separator(char letter)
{
    return letter == '\\' || letter == '/';
}

/* Writes "<folder>\<name>". Returns the position of the name, or 0 if it does not fit. */
static size_t join(char *path, size_t folder, const char *name)
{
    const size_t start = folder + (folder > 0 && is_separator(path[folder - 1]) ? 0 : 1);
    const size_t length = strlen(name);
    if (start + length >= ALR_MAX_FILE_PATH_BYTES) {
        return 0;
    }
    path[start - 1] = '\\';
    alr_copy(path + start, name, length + 1);
    return start;
}

/* Windows gives these names to devices in each folder, also with an extension: "NUL.txt". */
static bool is_device(const wchar_t *name)
{
    static const wchar_t *const devices[] = {L"CON", L"PRN", L"AUX", L"NUL", L"CONIN$", L"CONOUT$"};
    wchar_t base[DEVICE_CHARS];
    size_t length = wcscspn(name, L".");
    while (length > 0 && name[length - 1] == L' ') {
        length--;
    }
    if (length == 0 || length >= DEVICE_CHARS) {
        return false;
    }
    alr_copy(base, name, length * sizeof *base);
    base[length] = L'\0';
    for (size_t i = 0; i < sizeof devices / sizeof devices[0]; i++) {
        if (CompareStringOrdinal(base, -1, devices[i], -1, TRUE) == CSTR_EQUAL) {
            return true;
        }
    }
    /* COM1 to COM9 and LPT1 to LPT9. The small raised digits 1, 2 and 3 count too. */
    if (length != 4 || wcschr(L"123456789\x00B9\x00B2\x00B3", base[3]) == NULL) {
        return false;
    }
    return CompareStringOrdinal(base, 3, L"COM", 3, TRUE) == CSTR_EQUAL ||
           CompareStringOrdinal(base, 3, L"LPT", 3, TRUE) == CSTR_EQUAL;
}

/* True if Windows uses the name with no change. */
static bool name_is_correct(const wchar_t *name)
{
    const size_t length = wcslen(name);
    if (length == 0 || length >= MAX_PATH || name[length - 1] == L'.' || name[length - 1] == L' ') {
        return false; /* "." and ".." are here too. */
    }
    for (size_t i = 0; i < length; i++) {
        if (name[i] < L' ' || wcschr(L"<>:\"/\\|?*", name[i]) != NULL) {
            return false;
        }
    }
    return !is_device(name);
}

enum alr_disk_status alr_new_entry(const char *folder, const char *name, char path[ALR_MAX_FILE_PATH_BYTES],
                                   bool *exists, enum alr_entry_kind *kind)
{
    wchar_t wide_name[MAX_PATH];
    wchar_t wide[ALR_WIDE_PATH_CHARS];
    WIN32_FIND_DATAW data;
    const size_t length = strlen(folder);
    *exists = false;
    if (!alr_windows_wide(name, wide_name, MAX_PATH) || !name_is_correct(wide_name)) {
        return ALR_DISK_NAME;
    }
    if (length == 0 || length >= ALR_MAX_FILE_PATH_BYTES) {
        return ALR_DISK_BAD_PATH;
    }
    alr_copy(path, folder, length + 1);
    if (join(path, length, name) == 0) {
        return ALR_DISK_BAD_PATH;
    }
    const enum alr_disk_status status = alr_windows_disk_path(path, wide);
    if (status != ALR_DISK_OK) {
        return status;
    }
    HANDLE list = FindFirstFileExW(wide, FindExInfoBasic, &data, FindExSearchNameMatch, NULL, 0);
    if (list == INVALID_HANDLE_VALUE) {
        const DWORD error = GetLastError();
        return error == ERROR_FILE_NOT_FOUND ? ALR_DISK_OK : alr_windows_disk_reason(error);
    }
    (void)FindClose(list); /* It was only for reading. */
    *exists = true;
    *kind = kind_of(data.dwFileAttributes, data.dwReserved0);
    if (*kind == ALR_ENTRY_LINK) {
        return ALR_DISK_LINK;
    }
    /* Without this check, "a" and "A" of a Linux folder become one file. A short name such as "PROGRA~1" is
     * also another name of an entry. */
    return wcscmp(data.cFileName, wide_name) == 0 ? ALR_DISK_OK : ALR_DISK_OTHER_CASE;
}

enum alr_disk_status alr_new_folder(const char *path, uint32_t mode, bool *made)
{
    wchar_t wide[ALR_WIDE_PATH_CHARS];
    (void)mode; /* Windows has no such permissions. The access list comes from the folder above. */
    *made = false;
    enum alr_disk_status status = alr_windows_disk_path(path, wide);
    if (status != ALR_DISK_OK) {
        return status;
    }
    const DWORD attributes = GetFileAttributesW(wide);
    if (attributes != INVALID_FILE_ATTRIBUTES) {
        return (attributes & FILE_ATTRIBUTE_DIRECTORY) != 0 ? ALR_DISK_OK : ALR_DISK_NOT_FOLDER;
    }
    const size_t length = wcslen(wide);
    if (length > 0 && wide[length - 1] == L'\\') {
        wide[length - 1] = L'\0';
    }
    status = alr_windows_create_folders(wide);
    if (status != ALR_DISK_OK) {
        return status;
    }
    *made = CreateDirectoryW(wide, NULL) != 0;
    return *made ? ALR_DISK_OK : alr_windows_disk_reason(GetLastError());
}

enum alr_disk_status alr_new_folder_finish(const char *path, uint32_t mode)
{
    (void)path;
    (void)mode;
    return ALR_DISK_OK;
}
