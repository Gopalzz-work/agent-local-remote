#include "platform/records.h"

#include <stdio.h>

#include "platform/files.h"
#include "platform/windows_common.h"

enum { TICKS_PER_SECOND = 10000000 };

static bool open_record(const char *path, DWORD share, DWORD mode, struct alr_record *record)
{
    wchar_t wide[ALR_MAX_PATH_BYTES];
    SECURITY_ATTRIBUTES attributes;
    record->descriptor = -1;
    record->handle = NULL;
    if (!alr_windows_wide(path, wide, ALR_MAX_PATH_BYTES) || !alr_windows_private(&attributes)) {
        return false;
    }
    /* With only this right, Windows adds each block at the current end of the file. */
    HANDLE file = CreateFileW(wide, FILE_APPEND_DATA, share, &attributes, mode, FILE_ATTRIBUTE_NORMAL, NULL);
    (void)LocalFree(attributes.lpSecurityDescriptor); /* It fails only for a wrong pointer. */
    if (file == INVALID_HANDLE_VALUE) {
        return false;
    }
    record->handle = file;
    return true;
}

bool alr_record_create(const char *path, struct alr_record *record)
{
    return open_record(path, FILE_SHARE_READ, CREATE_NEW, record);
}

bool alr_record_append(const char *path, const uint8_t *data, size_t size)
{
    struct alr_record record;
    if (!open_record(path, FILE_SHARE_READ | FILE_SHARE_WRITE | FILE_SHARE_DELETE, OPEN_ALWAYS, &record)) {
        return false;
    }
    const bool written = alr_record_write(&record, data, size);
    return alr_record_close(&record) && written;
}

bool alr_record_write(struct alr_record *record, const uint8_t *data, size_t size)
{
    DWORD done = 0;
    return size <= MAXDWORD && WriteFile(record->handle, data, (DWORD)size, &done, NULL) && done == size;
}

bool alr_record_close(struct alr_record *record)
{
    const bool closed = record->handle == NULL || CloseHandle(record->handle);
    record->handle = NULL;
    return closed;
}

static uint64_t ticks(FILETIME time)
{
    return ((uint64_t)time.dwHighDateTime << 32U) | time.dwLowDateTime;
}

static void remove_if_old(const char *folder, const WIN32_FIND_DATAW *entry, uint64_t limit)
{
    char name[ALR_MAX_PATH_BYTES];
    char path[ALR_MAX_PATH_BYTES];
    const DWORD other = FILE_ATTRIBUTE_DIRECTORY | FILE_ATTRIBUTE_REPARSE_POINT;
    if ((entry->dwFileAttributes & other) == 0 && ticks(entry->ftLastWriteTime) < limit &&
        WideCharToMultiByte(CP_UTF8, WC_ERR_INVALID_CHARS, entry->cFileName, -1, name, (int)sizeof name, NULL,
                            NULL) > 0 &&
        alr_path_join(folder, name, path, sizeof path)) {
        (void)alr_file_remove(path); /* The next call tries again. */
    }
}

void alr_records_remove_old(const char *folder, uint32_t seconds)
{
    char pattern[ALR_MAX_PATH_BYTES];
    wchar_t wide[ALR_MAX_PATH_BYTES];
    WIN32_FIND_DATAW entry;
    if (!alr_path_join(folder, "*", pattern, sizeof pattern) ||
        !alr_windows_wide(pattern, wide, ALR_MAX_PATH_BYTES)) {
        return;
    }
    HANDLE list = FindFirstFileW(wide, &entry);
    if (list == INVALID_HANDLE_VALUE) {
        return; /* Nothing was saved yet. */
    }
    FILETIME now;
    GetSystemTimeAsFileTime(&now);
    const uint64_t limit = ticks(now) - ((uint64_t)seconds * TICKS_PER_SECOND);
    BOOL more = TRUE;
    while (more) {
        remove_if_old(folder, &entry, limit);
        more = FindNextFileW(list, &entry);
    }
    (void)FindClose(list); /* It was only for reading. */
}

bool alr_record_time(char *text, size_t size)
{
    SYSTEMTIME now;
    GetSystemTime(&now);
    const int length = snprintf(text, size, "%04u-%02u-%02uT%02u:%02u:%02uZ", (unsigned)now.wYear,
                                (unsigned)now.wMonth, (unsigned)now.wDay, (unsigned)now.wHour,
                                (unsigned)now.wMinute, (unsigned)now.wSecond);
    return length > 0 && (size_t)length < size;
}

uint32_t alr_record_process(void)
{
    return GetCurrentProcessId();
}
