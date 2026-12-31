#include "platform/store.h"

#include <string.h>

#include "platform/windows_common.h"

enum { SHARE_ALL = FILE_SHARE_READ | FILE_SHARE_WRITE | FILE_SHARE_DELETE, NAME_BYTES = 3 * MAX_PATH };

bool alr_store_create(const char *path, struct alr_store *store)
{
    wchar_t wide[ALR_MAX_PATH_BYTES];
    SECURITY_ATTRIBUTES attributes;
    store->descriptor = -1;
    store->handle = NULL;
    if (!alr_windows_wide(path, wide, ALR_MAX_PATH_BYTES) || !alr_windows_private(&attributes)) {
        return false;
    }
    HANDLE file =
        CreateFileW(wide, FILE_APPEND_DATA, SHARE_ALL, &attributes, CREATE_ALWAYS, FILE_ATTRIBUTE_NORMAL, NULL);
    (void)LocalFree(attributes.lpSecurityDescriptor); /* It fails only for a wrong pointer. */
    store->handle = file == INVALID_HANDLE_VALUE ? NULL : file;
    return store->handle != NULL;
}

bool alr_store_add(struct alr_store *store, const uint8_t *data, size_t size)
{
    DWORD part = 0;
    return size <= MAXDWORD && WriteFile(store->handle, data, (DWORD)size, &part, NULL) && part == size;
}

void alr_store_close(struct alr_store *store)
{
    if (store->handle != NULL) {
        (void)CloseHandle(store->handle); /* Each write was checked. */
        store->handle = NULL;
    }
}

enum alr_file_status alr_store_read(const char *path, uint32_t offset, uint8_t *data, size_t size,
                                    size_t *done)
{
    wchar_t wide[ALR_MAX_PATH_BYTES];
    *done = 0;
    if (size > MAXDWORD || !alr_windows_wide(path, wide, ALR_MAX_PATH_BYTES)) {
        return ALR_FILE_FAILED;
    }
    HANDLE file = CreateFileW(wide, GENERIC_READ, SHARE_ALL, NULL, OPEN_EXISTING, FILE_ATTRIBUTE_NORMAL, NULL);
    if (file == INVALID_HANDLE_VALUE) {
        const DWORD error = GetLastError();
        return error == ERROR_FILE_NOT_FOUND || error == ERROR_PATH_NOT_FOUND ? ALR_FILE_MISSING
                                                                             : ALR_FILE_FAILED;
    }
    OVERLAPPED place = {.Offset = offset};
    DWORD part = 0;
    const bool good = ReadFile(file, data, (DWORD)size, &part, &place) || GetLastError() == ERROR_HANDLE_EOF;
    (void)CloseHandle(file); /* It was only for reading. */
    *done = part;
    return good ? ALR_FILE_OK : ALR_FILE_FAILED;
}

/* The search for all names in a folder. */
static HANDLE find_first(const char *path, WIN32_FIND_DATAW *item)
{
    char pattern[ALR_MAX_PATH_BYTES];
    wchar_t wide[ALR_MAX_PATH_BYTES];
    if (!alr_path_join(path, "*", pattern, sizeof pattern) ||
        !alr_windows_wide(pattern, wide, ALR_MAX_PATH_BYTES)) {
        SetLastError(ERROR_INVALID_NAME);
        return INVALID_HANDLE_VALUE;
    }
    return FindFirstFileW(wide, item);
}

static bool name_of(const WIN32_FIND_DATAW *item, char *name, size_t size)
{
    return WideCharToMultiByte(CP_UTF8, 0, item->cFileName, -1, name, (int)size, NULL, NULL) > 0;
}

size_t alr_store_numbers(const char *path, uint32_t *numbers, size_t limit)
{
    WIN32_FIND_DATAW item;
    char name[NAME_BYTES];
    size_t count = 0;
    HANDLE search = find_first(path, &item);
    /* Windows gives a list with an end. */
    for (bool more = search != INVALID_HANDLE_VALUE; more && count < limit;
         more = FindNextFileW(search, &item) != 0) {
        if (name_of(&item, name, sizeof name) && alr_store_number(name, &numbers[count])) {
            count++;
        }
    }
    if (search != INVALID_HANDLE_VALUE) {
        (void)FindClose(search); /* It was only for reading. */
    }
    return count;
}

bool alr_store_remove(const char *path)
{
    WIN32_FIND_DATAW item;
    char name[NAME_BYTES];
    char full[ALR_MAX_PATH_BYTES];
    wchar_t wide[ALR_MAX_PATH_BYTES];
    HANDLE search = find_first(path, &item);
    if (search == INVALID_HANDLE_VALUE) {
        const DWORD error = GetLastError();
        return error == ERROR_FILE_NOT_FOUND || error == ERROR_PATH_NOT_FOUND;
    }
    for (bool more = true; more; more = FindNextFileW(search, &item) != 0) {
        if ((item.dwFileAttributes & FILE_ATTRIBUTE_DIRECTORY) == 0 && name_of(&item, name, sizeof name) &&
            alr_path_join(path, name, full, sizeof full) && alr_windows_wide(full, wide, ALR_MAX_PATH_BYTES)) {
            /* RemoveDirectoryW finds each failure. alr_file_remove would wait for each file that is in use. */
            (void)DeleteFileW(wide);
        }
    }
    (void)FindClose(search); /* It was only for reading. */
    return alr_windows_wide(path, wide, ALR_MAX_PATH_BYTES) && RemoveDirectoryW(wide) != 0;
}
