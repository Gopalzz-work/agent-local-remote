#include "platform/folder.h"

#include <assert.h>
#include <string.h>
#include <wchar.h>

#include "common/bytes.h"
#include "platform/disk_windows.h"

#include <winternl.h>

/* Not in winternl.h. The system does not follow a link at any place of the name. */
#define ALR_OBJ_DONT_REPARSE 0x1000U

_Static_assert(sizeof(wchar_t) == sizeof(uint16_t), "a name must have UTF-16");

/* Seconds from 1601 to 1970, and the time units in one second. */
#define EPOCH_SECONDS INT64_C(11644473600)
#define UNITS_PER_SECOND INT64_C(10000000)

/* Special files that Linux programs make on a Windows disk: socket, pipe, two kinds of devices. */
static const DWORD special_tags[] = {0x80000023U, 0x80000024U, 0x80000025U, 0x80000026U};

bool alr_folder_windows_names(void)
{
    return true;
}

static enum alr_entry_kind kind_of(DWORD attributes, DWORD tag)
{
    if ((attributes & FILE_ATTRIBUTE_REPARSE_POINT) != 0) {
        /* The other tags belong to normal files and folders, for example of OneDrive. */
        if (IsReparseTagNameSurrogate(tag)) {
            return ALR_ENTRY_LINK;
        }
        for (size_t i = 0; i < sizeof special_tags / sizeof special_tags[0]; i++) {
            if (tag == special_tags[i]) {
                return ALR_ENTRY_SPECIAL;
            }
        }
    }
    return (attributes & FILE_ATTRIBUTE_DIRECTORY) != 0 ? ALR_ENTRY_FOLDER : ALR_ENTRY_FILE;
}

static void set_name(struct alr_folder *folder, const wchar_t *name, size_t chars)
{
    assert(chars <= ALR_MAX_FILE_NAME_CHARS);
    alr_copy(folder->name, name, chars * sizeof *name);
    folder->name[chars] = 0;
    folder->name_size = chars;
}

/* A part of a name that is not correct UTF-16 becomes U+FFFD. */
static bool set_text(const struct alr_folder *folder, struct alr_entry *entry)
{
    const int size = WideCharToMultiByte(CP_UTF8, 0, folder->name, (int)folder->name_size, entry->name,
                                         (int)sizeof entry->name - 1, NULL, NULL);
    entry->name[size > 0 ? size : 0] = '\0';
    return size > 0;
}

static void take(struct alr_folder *folder, HANDLE handle)
{
    folder->handle = handle;
    folder->descriptor = -1;
    folder->open = true;
    folder->started = false;
    folder->volume = 0;
    folder->next = 0;
    folder->used = 0;
    folder->name_size = 0;
}

static HANDLE open_folder(const wchar_t *path, DWORD access)
{
    return CreateFileW(path, access, FILE_SHARE_READ | FILE_SHARE_WRITE | FILE_SHARE_DELETE, NULL, OPEN_EXISTING,
                       FILE_FLAG_BACKUP_SEMANTICS, NULL);
}

static enum alr_disk_status kind_of_handle(HANDLE handle, enum alr_entry_kind *kind)
{
    FILE_ATTRIBUTE_TAG_INFO data;
    if (!GetFileInformationByHandleEx(handle, FileAttributeTagInfo, &data, sizeof data)) {
        return alr_windows_disk_reason(GetLastError());
    }
    *kind = kind_of(data.FileAttributes, data.ReparseTag);
    return ALR_DISK_OK;
}

enum alr_disk_status alr_folder_open(const char *path, struct alr_folder *folder)
{
    wchar_t wide[ALR_WIDE_PATH_CHARS];
    folder->open = false;
    enum alr_disk_status status = alr_windows_disk_path(path, wide);
    if (status != ALR_DISK_OK) {
        return status;
    }
    HANDLE handle = open_folder(wide, FILE_LIST_DIRECTORY | FILE_READ_ATTRIBUTES | SYNCHRONIZE);
    if (handle == INVALID_HANDLE_VALUE) {
        return alr_windows_disk_reason(GetLastError());
    }
    enum alr_entry_kind kind = ALR_ENTRY_FOLDER;
    status = kind_of_handle(handle, &kind);
    if (status == ALR_DISK_OK && kind != ALR_ENTRY_FOLDER) {
        status = ALR_DISK_NOT_FOLDER;
    }
    if (status != ALR_DISK_OK) {
        (void)CloseHandle(handle); /* Nothing was written, so no data can be lost. */
        return status;
    }
    take(folder, handle);
    return ALR_DISK_OK;
}

/* Removes the separators at the end, so that a link means the link and not its folder. */
static void trim(wchar_t *path)
{
    size_t length = wcslen(path);
    while (length > 0 && path[length - 1] == L'\\') {
        length--;
        path[length] = L'\0';
    }
}

enum alr_disk_status alr_folder_open_above(const char *path, struct alr_folder *folder, struct alr_entry *entry)
{
    wchar_t wide[ALR_WIDE_PATH_CHARS];
    folder->open = false;
    const enum alr_disk_status status = alr_windows_disk_path(path, wide);
    if (status != ALR_DISK_OK) {
        return status;
    }
    trim(wide);
    wchar_t *slash = wcsrchr(wide, L'\\');
    /* A colon is in the name of a drive or of an alternate stream. Neither is an entry of a folder. */
    if (slash == NULL || slash[1] == L'\0' || wcschr(slash, L':') != NULL ||
        wcslen(slash + 1) > ALR_MAX_FILE_NAME_CHARS || wcscmp(slash + 1, L".") == 0 || wcscmp(slash + 1, L"..") == 0) {
        return ALR_DISK_BAD_PATH;
    }
    const wchar_t first = slash[1];
    slash[1] = L'\0';
    HANDLE handle = open_folder(wide, FILE_READ_ATTRIBUTES | FILE_TRAVERSE | SYNCHRONIZE);
    if (handle == INVALID_HANDLE_VALUE) {
        return alr_windows_disk_reason(GetLastError());
    }
    slash[1] = first;
    take(folder, handle);
    set_name(folder, slash + 1, wcslen(slash + 1));
    entry->detailed = false;
    const enum alr_disk_status found = set_text(folder, entry) ? alr_folder_details(folder, entry) : ALR_DISK_BAD_PATH;
    if (found != ALR_DISK_OK) {
        alr_folder_close(folder);
    }
    return found;
}

uint32_t alr_folder_mode(const struct alr_folder *folder)
{
    (void)folder;
    return ALR_DISK_MODE_DEFAULT;
}

void alr_folder_close(struct alr_folder *folder)
{
    if (folder->open) {
        (void)CloseHandle(folder->handle); /* Nothing was written, so no data can be lost. */
    }
    folder->open = false;
}

/* Reads the next entries into <data>. No entry: <used> is 0. */
static enum alr_disk_status fill(struct alr_folder *folder)
{
    const FILE_INFO_BY_HANDLE_CLASS part = folder->started ? FileFullDirectoryInfo : FileFullDirectoryRestartInfo;
    folder->next = 0;
    folder->used = 0;
    if (GetFileInformationByHandleEx(folder->handle, part, folder->data, sizeof folder->data)) {
        folder->started = true;
        folder->used = sizeof folder->data;
        return ALR_DISK_OK;
    }
    const DWORD error = GetLastError();
    /* An empty disk without "." and ".." gives FILE_NOT_FOUND. */
    return error == ERROR_NO_MORE_FILES || error == ERROR_FILE_NOT_FOUND ? ALR_DISK_OK
                                                                        : alr_windows_disk_reason(error);
}

static bool is_dots(const wchar_t *name, size_t chars)
{
    return (chars == 1 && name[0] == L'.') || (chars == 2 && name[0] == L'.' && name[1] == L'.');
}

static int64_t unix_time(LARGE_INTEGER time)
{
    return time.QuadPart / UNITS_PER_SECOND - EPOCH_SECONDS;
}

enum alr_disk_status alr_folder_next(struct alr_folder *folder, struct alr_entry *entry, bool *found)
{
    assert(folder->open);
    *found = false;
    /* Each pass takes one name or ends. */
    while (!*found) {
        if (folder->next == folder->used) {
            const enum alr_disk_status status = fill(folder);
            if (status != ALR_DISK_OK || folder->used == 0) {
                return status;
            }
        }
        const uint8_t *bytes = (const uint8_t *)folder->data + folder->next;
        const FILE_FULL_DIR_INFO *item = (const FILE_FULL_DIR_INFO *)(const void *)bytes;
        const size_t chars = item->FileNameLength / sizeof(wchar_t);
        folder->next = item->NextEntryOffset == 0 ? folder->used : folder->next + item->NextEntryOffset;
        if (is_dots(item->FileName, chars) || chars == 0 || chars > ALR_MAX_FILE_NAME_CHARS) {
            continue;
        }
        set_name(folder, item->FileName, chars);
        /* EaSize has the tag of a link. */
        entry->kind = kind_of(item->FileAttributes, item->EaSize);
        entry->size = (uint64_t)item->EndOfFile.QuadPart;
        entry->modified = unix_time(item->LastWriteTime);
        entry->detailed = true;
        *found = set_text(folder, entry);
    }
    return ALR_DISK_OK;
}

enum alr_disk_status alr_folder_rewind(struct alr_folder *folder)
{
    folder->started = false;
    folder->next = 0;
    folder->used = 0;
    return ALR_DISK_OK;
}

/* Opens the current entry from the handle of its folder. A link is opened itself. */
static enum alr_disk_status open_entry(struct alr_folder *folder, ACCESS_MASK access, ULONG share, ULONG options,
                                       HANDLE *handle)
{
    UNICODE_STRING name = {.Length = (USHORT)(folder->name_size * sizeof(wchar_t)),
                           .MaximumLength = (USHORT)(folder->name_size * sizeof(wchar_t)),
                           .Buffer = folder->name};
    OBJECT_ATTRIBUTES place;
    IO_STATUS_BLOCK result;
    InitializeObjectAttributes(&place, &name, OBJ_CASE_INSENSITIVE | ALR_OBJ_DONT_REPARSE, folder->handle, NULL);
    const NTSTATUS status =
        NtCreateFile(handle, access | FILE_READ_ATTRIBUTES | SYNCHRONIZE, &place, &result, NULL, 0, share, FILE_OPEN,
                     options | FILE_OPEN_REPARSE_POINT | FILE_SYNCHRONOUS_IO_NONALERT | FILE_OPEN_FOR_BACKUP_INTENT,
                     NULL, 0);
    return NT_SUCCESS(status) ? ALR_DISK_OK : alr_windows_disk_reason(RtlNtStatusToDosError(status));
}

enum { SHARE_ALL = FILE_SHARE_READ | FILE_SHARE_WRITE | FILE_SHARE_DELETE };

enum alr_disk_status alr_folder_details(struct alr_folder *folder, struct alr_entry *entry)
{
    HANDLE handle = NULL;
    BY_HANDLE_FILE_INFORMATION data = {0};
    if (entry->detailed) {
        return ALR_DISK_OK;
    }
    enum alr_disk_status status = open_entry(folder, 0, SHARE_ALL, 0, &handle);
    if (status != ALR_DISK_OK) {
        return status;
    }
    status = kind_of_handle(handle, &entry->kind);
    if (status == ALR_DISK_OK && !GetFileInformationByHandle(handle, &data)) {
        status = alr_windows_disk_reason(GetLastError());
    }
    (void)CloseHandle(handle); /* Nothing was written, so no data can be lost. */
    if (status == ALR_DISK_OK) {
        const LARGE_INTEGER time = {.LowPart = data.ftLastWriteTime.dwLowDateTime,
                                    .HighPart = (LONG)data.ftLastWriteTime.dwHighDateTime};
        entry->size = ((uint64_t)data.nFileSizeHigh << 32U) | data.nFileSizeLow;
        entry->modified = unix_time(time);
        entry->detailed = true;
    }
    return status;
}

enum alr_disk_status alr_folder_enter(struct alr_folder *folder, enum alr_folder_use use, struct alr_folder *child)
{
    assert(folder->open);
    const bool deletes = use == ALR_FOLDER_DELETE;
    HANDLE handle = NULL;
    enum alr_entry_kind kind = ALR_ENTRY_FOLDER;
    child->open = false;
    /* Without FILE_SHARE_DELETE, no program can move the folder away while its content is deleted. */
    enum alr_disk_status status =
        open_entry(folder, FILE_LIST_DIRECTORY | FILE_TRAVERSE | (deletes ? DELETE : 0U),
                   deletes ? FILE_SHARE_READ | FILE_SHARE_WRITE : (ULONG)SHARE_ALL, 0, &handle);
    if (status != ALR_DISK_OK) {
        return status;
    }
    status = kind_of_handle(handle, &kind);
    if (status == ALR_DISK_OK && kind != ALR_ENTRY_FOLDER) {
        status = ALR_DISK_CHANGED;
    }
    if (status != ALR_DISK_OK) {
        (void)CloseHandle(handle); /* Nothing was written, so no data can be lost. */
        return status;
    }
    take(child, handle);
    return ALR_DISK_OK;
}

enum alr_disk_status alr_folder_open_file(struct alr_folder *folder, struct alr_disk_file *file)
{
    *file = (struct alr_disk_file){.descriptor = -1};
    HANDLE handle = NULL;
    FILE_ATTRIBUTE_TAG_INFO data = {0};
    enum alr_disk_status status = open_entry(folder, FILE_READ_DATA, SHARE_ALL, FILE_NON_DIRECTORY_FILE, &handle);
    if (status != ALR_DISK_OK) {
        return status;
    }
    if (!GetFileInformationByHandleEx(handle, FileAttributeTagInfo, &data, sizeof data)) {
        status = alr_windows_disk_reason(GetLastError());
    } else if (kind_of(data.FileAttributes, data.ReparseTag) != ALR_ENTRY_FILE) {
        status = ALR_DISK_SPECIAL;
    }
    if (status != ALR_DISK_OK) {
        (void)CloseHandle(handle); /* Nothing was written, so no data can be lost. */
        return status;
    }
    if ((data.FileAttributes & FILE_ATTRIBUTE_REPARSE_POINT) != 0) {
        /* A normal file with a tag, for example of OneDrive or of a disk with deduplication. This handle
         * can give the raw data of the tag, and a second one gives the content. */
        HANDLE content = ReOpenFile(handle, GENERIC_READ, SHARE_ALL, 0);
        (void)CloseHandle(handle); /* Nothing was written, so no data can be lost. */
        if (content == INVALID_HANDLE_VALUE) {
            return alr_windows_disk_reason(GetLastError());
        }
        handle = content;
    }
    return alr_windows_disk_take(handle, file);
}

/* Marks the entry for deletion. It goes away when the handle closes. */
static enum alr_disk_status dispose(HANDLE handle)
{
    /* The name is free immediately, also if another program still has the file open. */
    FILE_DISPOSITION_INFO_EX full = {.Flags = FILE_DISPOSITION_FLAG_DELETE | FILE_DISPOSITION_FLAG_POSIX_SEMANTICS |
                                              FILE_DISPOSITION_FLAG_IGNORE_READONLY_ATTRIBUTE};
    if (SetFileInformationByHandle(handle, FileDispositionInfoEx, &full, sizeof full)) {
        return ALR_DISK_OK;
    }
    DWORD error = GetLastError();
    if (error == ERROR_INVALID_PARAMETER || error == ERROR_NOT_SUPPORTED || error == ERROR_INVALID_FUNCTION) {
        /* A disk that is not NTFS. */
        FILE_DISPOSITION_INFO simple = {.DeleteFile = TRUE};
        if (SetFileInformationByHandle(handle, FileDispositionInfo, &simple, sizeof simple)) {
            return ALR_DISK_OK;
        }
        error = GetLastError();
    }
    return error == ERROR_DIR_NOT_EMPTY ? ALR_DISK_NOT_EMPTY : alr_windows_disk_reason(error);
}

enum alr_disk_status alr_folder_remove(struct alr_folder *folder)
{
    HANDLE handle = NULL;
    enum alr_disk_status status = open_entry(folder, DELETE, SHARE_ALL, 0, &handle);
    if (status == ALR_DISK_OK) {
        status = dispose(handle);
        (void)CloseHandle(handle); /* The result of the deletion is known. */
    }
    return status;
}

enum alr_disk_status alr_folder_remove_entered(struct alr_folder *folder, struct alr_folder *child)
{
    (void)folder; /* The handle of the child is the folder itself, so its name is not necessary. */
    const enum alr_disk_status status = dispose(child->handle);
    if (status == ALR_DISK_OK) {
        alr_folder_close(child);
    }
    return status;
}

static bool is_folder(const wchar_t *path)
{
    const DWORD attributes = GetFileAttributesW(path);
    return attributes != INVALID_FILE_ATTRIBUTES && (attributes & FILE_ATTRIBUTE_DIRECTORY) != 0;
}

enum alr_disk_status alr_disk_move(const char *from, const char *to, bool replace)
{
    wchar_t old_path[ALR_WIDE_PATH_CHARS];
    wchar_t new_path[ALR_WIDE_PATH_CHARS];
    enum alr_disk_status status = alr_windows_disk_path(from, old_path);
    if (status == ALR_DISK_OK) {
        status = alr_windows_disk_path(to, new_path);
    }
    if (status != ALR_DISK_OK) {
        return status;
    }
    trim(old_path);
    trim(new_path);
    const size_t length = wcslen(old_path);
    if (_wcsnicmp(old_path, new_path, length) == 0 && new_path[length] == L'\\') {
        return ALR_DISK_INSIDE;
    }
    const bool replaces = replace && !is_folder(old_path) && !is_folder(new_path);
    if (MoveFileExW(old_path, new_path, replaces ? MOVEFILE_REPLACE_EXISTING : 0U)) {
        return ALR_DISK_OK;
    }
    switch (GetLastError()) {
    case ERROR_ALREADY_EXISTS:
    case ERROR_FILE_EXISTS:
        return ALR_DISK_EXISTS;
    case ERROR_NOT_SAME_DEVICE:
        return ALR_DISK_OTHER_DISK;
    default:
        return alr_windows_disk_reason(GetLastError());
    }
}
