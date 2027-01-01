#include "platform/disk.h"

#include <assert.h>
#include <stdio.h>
#include <string.h>
#include <wchar.h>

#include "common/bytes.h"
#include "platform/disk_windows.h"
#include "platform/files.h"
#include "platform/platform.h"

enum { PATH_CHARS = ALR_MAX_FILE_PATH_BYTES, PREFIX_CHARS = 8, SECURITY_BYTES = 65536 };

/* The attributes that a new version of a file keeps. */
#define KEPT_ATTRIBUTES (FILE_ATTRIBUTE_HIDDEN | FILE_ATTRIBUTE_SYSTEM | FILE_ATTRIBUTE_ARCHIVE | FILE_ATTRIBUTE_NOT_CONTENT_INDEXED)

enum alr_disk_status alr_windows_disk_reason(DWORD error)
{
    switch (error) {
    case ERROR_FILE_NOT_FOUND:
    case ERROR_PATH_NOT_FOUND:
    case ERROR_BAD_NETPATH:
    case ERROR_BAD_NET_NAME:
    case ERROR_NOT_READY:
        return ALR_DISK_MISSING;
    case ERROR_ACCESS_DENIED:
    case ERROR_WRITE_PROTECT:
    case ERROR_PRIVILEGE_NOT_HELD:
        return ALR_DISK_DENIED;
    case ERROR_UNTRUSTED_MOUNT_POINT:
        return ALR_DISK_UNTRUSTED_LINK;
    case ERROR_SHARING_VIOLATION:
    case ERROR_LOCK_VIOLATION:
    case ERROR_USER_MAPPED_FILE:
        return ALR_DISK_BUSY;
    case ERROR_DISK_FULL:
    case ERROR_HANDLE_DISK_FULL:
    case ERROR_DISK_QUOTA_EXCEEDED:
        return ALR_DISK_FULL;
    case ERROR_INVALID_NAME:
    case ERROR_BAD_PATHNAME:
    case ERROR_FILENAME_EXCED_RANGE:
    case ERROR_DIRECTORY:
        return ALR_DISK_BAD_PATH;
    default:
        return ALR_DISK_FAILED;
    }
}

enum alr_disk_status alr_windows_disk_path(const char *path, wchar_t result[ALR_WIDE_PATH_CHARS])
{
    wchar_t text[PATH_CHARS];
    if (path[0] == '\0' || !alr_windows_wide(path, text, PATH_CHARS)) {
        return ALR_DISK_BAD_PATH;
    }
    /* The prefix turns off the changes that Windows makes to a path, so they must occur before. */
    wchar_t *start = result + PREFIX_CHARS;
    const DWORD length = GetFullPathNameW(text, PATH_CHARS - PREFIX_CHARS, start, NULL);
    if (length == 0 || length >= PATH_CHARS - PREFIX_CHARS) {
        return ALR_DISK_BAD_PATH;
    }
    const wchar_t *prefix = L"\\\\?\\";
    if (wcsncmp(start, L"\\\\.\\", 4) == 0) {
        return ALR_DISK_SPECIAL; /* A device, for example NUL. */
    }
    if (wcsncmp(start, prefix, 4) == 0) {
        prefix = L"";
    } else if (start[0] == L'\\' && start[1] == L'\\') {
        prefix = L"\\\\?\\UNC\\";
        start += 2;
    }
    const size_t added = wcslen(prefix);
    const size_t size = wcslen(start) + 1;
    alr_move(result + added, start, size * sizeof *result);
    alr_copy(result, prefix, added * sizeof *result);
    return ALR_DISK_OK;
}

static uint64_t joined(DWORD high, DWORD low)
{
    return ((uint64_t)high << 32U) | low;
}

static bool stamp_of(HANDLE file, struct alr_disk_stamp *stamp)
{
    BY_HANDLE_FILE_INFORMATION data;
    FILE_BASIC_INFO times;
    if (!GetFileInformationByHandle(file, &data) ||
        !GetFileInformationByHandleEx(file, FileBasicInfo, &times, sizeof times)) {
        return false;
    }
    *stamp = (struct alr_disk_stamp){.volume = data.dwVolumeSerialNumber,
                                     .file = joined(data.nFileIndexHigh, data.nFileIndexLow),
                                     .size = joined(data.nFileSizeHigh, data.nFileSizeLow),
                                     .time = (uint64_t)times.LastWriteTime.QuadPart,
                                     .change = (uint64_t)times.ChangeTime.QuadPart};
    return true;
}

static enum alr_disk_status open_wide(const wchar_t *path, DWORD access, HANDLE *file)
{
    *file = CreateFileW(path, access, FILE_SHARE_READ | FILE_SHARE_WRITE | FILE_SHARE_DELETE, NULL, OPEN_EXISTING,
                        FILE_ATTRIBUTE_NORMAL, NULL);
    if (*file == INVALID_HANDLE_VALUE) {
        const DWORD error = GetLastError();
        const DWORD kind = GetFileAttributesW(path);
        const bool folder = kind != INVALID_FILE_ATTRIBUTES && (kind & FILE_ATTRIBUTE_DIRECTORY) != 0;
        return folder ? ALR_DISK_FOLDER : alr_windows_disk_reason(error);
    }
    if (GetFileType(*file) != FILE_TYPE_DISK) {
        (void)CloseHandle(*file); /* Nothing was written, so no data can be lost. */
        return ALR_DISK_SPECIAL;
    }
    return ALR_DISK_OK;
}

enum alr_disk_status alr_windows_disk_take(HANDLE handle, struct alr_disk_file *file)
{
    enum alr_disk_status status = ALR_DISK_OK;
    *file = (struct alr_disk_file){.handle = handle, .descriptor = -1, .mode = ALR_DISK_MODE_DEFAULT, .open = true};
    if (!stamp_of(handle, &file->stamp)) {
        status = alr_windows_disk_reason(GetLastError());
        alr_disk_close(file);
    }
    return status;
}

enum alr_disk_status alr_disk_open(const char *path, struct alr_disk_file *file)
{
    wchar_t wide[ALR_WIDE_PATH_CHARS];
    HANDLE handle = NULL;
    *file = (struct alr_disk_file){.descriptor = -1};
    enum alr_disk_status status = alr_windows_disk_path(path, wide);
    if (status == ALR_DISK_OK) {
        status = open_wide(wide, GENERIC_READ, &handle);
    }
    if (status != ALR_DISK_OK) {
        return status;
    }
    return alr_windows_disk_take(handle, file);
}

enum alr_disk_status alr_disk_open_input(struct alr_disk_file *file)
{
    *file = (struct alr_disk_file){.descriptor = -1};
    HANDLE handle = GetStdHandle(STD_INPUT_HANDLE);
    if (handle == NULL || handle == INVALID_HANDLE_VALUE) {
        return ALR_DISK_MISSING;
    }
    file->handle = handle;
    file->open = true;
    return ALR_DISK_OK;
}

enum alr_disk_status alr_disk_read(struct alr_disk_file *file, uint8_t *data, size_t size, size_t *done)
{
    assert(file->open);
    DWORD part = 0;
    *done = 0;
    if (!ReadFile(file->handle, data, size < MAXDWORD ? (DWORD)size : MAXDWORD, &part, NULL)) {
        const DWORD error = GetLastError();
        /* The program that wrote to the pipe ended. */
        return error == ERROR_BROKEN_PIPE || error == ERROR_HANDLE_EOF ? ALR_DISK_OK : alr_windows_disk_reason(error);
    }
    *done = part;
    return ALR_DISK_OK;
}

void alr_disk_close(struct alr_disk_file *file)
{
    if (file->open) {
        (void)CloseHandle(file->handle); /* Nothing was written, so no data can be lost. */
    }
    *file = (struct alr_disk_file){.descriptor = -1};
}

enum alr_disk_status alr_windows_create_folders(wchar_t *path)
{
    wchar_t *name = wcsrchr(path, L'\\');
    if (name == NULL) {
        return ALR_DISK_BAD_PATH;
    }
    /* A failure is not important here: it occurs for a drive and for each folder that exists. */
    for (wchar_t *end = path + 4; end <= name; end++) {
        if (*end == L'\\') {
            *end = L'\0';
            (void)CreateDirectoryW(path, NULL);
            *end = L'\\';
        }
    }
    const DWORD error = GetLastError();
    /* The separator stays, because "C:" is the drive and "C:\" is its folder. */
    const wchar_t first = name[1];
    name[1] = L'\0';
    const DWORD kind = GetFileAttributesW(path);
    name[1] = first;
    if (kind != INVALID_FILE_ATTRIBUTES) {
        return (kind & FILE_ATTRIBUTE_DIRECTORY) != 0 ? ALR_DISK_OK : ALR_DISK_MISSING;
    }
    return alr_windows_disk_reason(error);
}

/* While this is on, the system deletes the file when its handle closes, also after a forced end of the process. */
static bool set_deletes(struct alr_disk_replace *replace, bool on)
{
    FILE_DISPOSITION_INFO info = {.DeleteFile = on};
    if (!SetFileInformationByHandle(replace->handle, FileDispositionInfo, &info, sizeof info)) {
        return false;
    }
    replace->deletes = on;
    return true;
}

/* Makes the temporary file. Its name is short, because the name of the old file can have the full length. */
static enum alr_disk_status create_temporary(struct alr_disk_replace *replace, DWORD attributes)
{
    static uint32_t counter;
    wchar_t wide[PATH_CHARS];
    const char *slash = strrchr(replace->path, '\\');
    if (slash == NULL) {
        return ALR_DISK_BAD_PATH;
    }
    const int folder = (int)(slash - replace->path);
    /* To keep the owner of an old file. A network share can refuse it, and then the new file has the normal owner. */
    DWORD owner = replace->exists ? WRITE_OWNER : 0;
    for (int i = 0; i < ALR_TEMPORARY_NAME_TRIES; i++) {
        counter++;
        const int length = snprintf(replace->temporary, sizeof replace->temporary, "%.*s\\.alr-%lx-%llx-%x.tmp",
                                    folder, replace->path, GetCurrentProcessId(),
                                    (unsigned long long)GetTickCount64(), (unsigned)counter);
        if (length <= 0 || (size_t)length >= sizeof replace->temporary ||
            !alr_windows_wide(replace->temporary, wide, PATH_CHARS)) {
            replace->temporary[0] = '\0';
            return ALR_DISK_BAD_PATH;
        }
        HANDLE file = CreateFileW(wide, GENERIC_WRITE | WRITE_DAC | DELETE | owner, 0, NULL, CREATE_NEW,
                                  attributes == 0 ? FILE_ATTRIBUTE_NORMAL : attributes, NULL);
        if (file != INVALID_HANDLE_VALUE) {
            replace->handle = file;
            replace->open = true;
            (void)set_deletes(replace, true); /* Without it, only a forced end leaves the file. */
            return ALR_DISK_OK;
        }
        const DWORD error = GetLastError();
        replace->temporary[0] = '\0';
        if (error == ERROR_ACCESS_DENIED && owner != 0) {
            owner = 0;
        } else if (error != ERROR_FILE_EXISTS) {
            return alr_windows_disk_reason(error);
        }
    }
    return ALR_DISK_FAILED;
}

/* Gives the new file the access list, the owner and the creation time of the old one, before it has data. */
static enum alr_disk_status copy_rights(HANDLE old, HANDLE file)
{
    static union {
        SECURITY_DESCRIPTOR align;
        BYTE bytes[SECURITY_BYTES];
    } rights;
    DWORD size = 0;
    SECURITY_DESCRIPTOR_CONTROL control = 0;
    DWORD revision = 0;
    if (!GetKernelObjectSecurity(old, OWNER_SECURITY_INFORMATION | DACL_SECURITY_INFORMATION, &rights, sizeof rights, &size)) {
        /* Some volumes, for example FAT, have no access lists. */
        const DWORD error = GetLastError();
        return error == ERROR_NOT_SUPPORTED || error == ERROR_INVALID_FUNCTION ? ALR_DISK_OK : ALR_DISK_RIGHTS;
    }
    if (!GetSecurityDescriptorControl(&rights, &control, &revision)) {
        return ALR_DISK_RIGHTS;
    }
    /* Without this request, Windows clears the flag that the list came from the folder above. */
    if ((control & SE_DACL_AUTO_INHERITED) != 0 &&
        !SetSecurityDescriptorControl(&rights, SE_DACL_AUTO_INHERIT_REQ, SE_DACL_AUTO_INHERIT_REQ)) {
        return ALR_DISK_RIGHTS;
    }
    if (!SetKernelObjectSecurity(file, DACL_SECURITY_INFORMATION, &rights)) {
        return ALR_DISK_RIGHTS;
    }
    /* Windows permits only the person and the groups of an administrator as the new owner. In each other case the file has
     * the owner of a new file, and the old owner has only the rights of the access list. */
    (void)SetKernelObjectSecurity(file, OWNER_SECURITY_INFORMATION, &rights);
    FILETIME created;
    if (GetFileTime(old, &created, NULL, NULL)) {
        (void)SetFileTime(file, &created, NULL, NULL); /* The time is only information. */
    }
    return ALR_DISK_OK;
}

/* Links lead to another path, and the path of the person can have other upper case letters. */
static bool real_path(HANDLE file, const wchar_t *path, char *result)
{
    wchar_t real[PATH_CHARS];
    const DWORD length = GetFinalPathNameByHandleW(file, real, PATH_CHARS, FILE_NAME_NORMALIZED | VOLUME_NAME_DOS);
    /* Some drivers do not know the path of an open file. */
    return alr_windows_narrow(length > 0 && length < PATH_CHARS ? real : path, result, ALR_MAX_FILE_PATH_BYTES);
}

enum alr_disk_status alr_disk_replace_start(const char *path, struct alr_disk_replace *replace)
{
    wchar_t wide[ALR_WIDE_PATH_CHARS];
    HANDLE old = NULL;
    replace->open = false;
    replace->exists = false;
    replace->no_wait = false;
    replace->set_mode = false;
    replace->deletes = false;
    replace->expected = false;
    replace->temporary[0] = '\0';
    enum alr_disk_status status = alr_windows_disk_path(path, wide);
    if (status != ALR_DISK_OK) {
        return status;
    }
    /* The right to write is only a check. It finds a read-only file early. */
    status = open_wide(wide, GENERIC_READ | GENERIC_WRITE, &old);
    if (status == ALR_DISK_MISSING) {
        if (GetFileAttributesW(wide) != INVALID_FILE_ATTRIBUTES) {
            return status; /* A link to a file that does not exist. */
        }
        status = alr_windows_create_folders(wide);
        if (status == ALR_DISK_OK && !alr_windows_narrow(wide, replace->path, sizeof replace->path)) {
            status = ALR_DISK_BAD_PATH;
        }
        return status == ALR_DISK_OK ? create_temporary(replace, 0) : status;
    }
    if (status != ALR_DISK_OK) {
        return status;
    }
    BY_HANDLE_FILE_INFORMATION data;
    replace->exists = true;
    if (!GetFileInformationByHandle(old, &data)) {
        status = alr_windows_disk_reason(GetLastError());
    } else if (!real_path(old, wide, replace->path)) {
        status = ALR_DISK_BAD_PATH;
    } else {
        status = create_temporary(replace, data.dwFileAttributes & (DWORD)KEPT_ATTRIBUTES);
    }
    if (status == ALR_DISK_OK) {
        status = copy_rights(old, replace->handle);
    }
    (void)CloseHandle(old); /* Nothing was written, so no data can be lost. */
    return status;
}

enum alr_disk_status alr_disk_replace_start_mode(const char *path, uint32_t mode, struct alr_disk_replace *replace)
{
    (void)mode; /* Windows has no such permissions. */
    return alr_disk_replace_start(path, replace);
}

void alr_disk_replace_expect(struct alr_disk_replace *replace, const struct alr_disk_stamp *stamp)
{
    replace->stamp = *stamp;
    replace->expected = true;
}

enum alr_disk_status alr_disk_replace_write(struct alr_disk_replace *replace, const uint8_t *data, size_t size)
{
    assert(replace->open);
    size_t done = 0;
    while (done < size) {
        const size_t left = size - done;
        DWORD part = 0;
        if (!WriteFile(replace->handle, data + done, left < MAXDWORD ? (DWORD)left : MAXDWORD, &part, NULL)) {
            return alr_windows_disk_reason(GetLastError());
        }
        done += part;
    }
    return ALR_DISK_OK;
}

enum alr_disk_status alr_disk_replace_save(struct alr_disk_replace *replace)
{
    assert(replace->open);
    return FlushFileBuffers(replace->handle) ? ALR_DISK_OK : alr_windows_disk_reason(GetLastError());
}

static bool is_expected(const struct alr_disk_replace *replace, const wchar_t *path)
{
    HANDLE file = NULL;
    struct alr_disk_stamp now = {0};
    const struct alr_disk_stamp *old = &replace->stamp;
    if (open_wide(path, FILE_READ_ATTRIBUTES, &file) != ALR_DISK_OK) {
        return false;
    }
    const bool known = stamp_of(file, &now);
    (void)CloseHandle(file); /* Nothing was written, so no data can be lost. */
    return known && now.volume == old->volume && now.file == old->file && now.size == old->size &&
           now.time == old->time && now.change == old->change;
}

enum alr_disk_status alr_disk_replace_commit(struct alr_disk_replace *replace)
{
    wchar_t path[PATH_CHARS];
    wchar_t temporary[PATH_CHARS];
    if (!alr_windows_wide(replace->path, path, PATH_CHARS) ||
        !alr_windows_wide(replace->temporary, temporary, PATH_CHARS)) {
        return ALR_DISK_BAD_PATH;
    }
    if (replace->open) {
        const bool saved = (replace->no_wait || FlushFileBuffers(replace->handle) != 0) &&
                           (!replace->deletes || set_deletes(replace, false));
        const DWORD error = GetLastError();
        const bool closed = CloseHandle(replace->handle) != 0;
        replace->open = false;
        if (!saved || !closed) {
            return alr_windows_disk_reason(saved ? GetLastError() : error);
        }
    }
    if (replace->expected && !is_expected(replace, path)) {
        return ALR_DISK_CHANGED;
    }
    const DWORD wait = replace->no_wait ? 0 : MOVEFILE_WRITE_THROUGH;
    if (!MoveFileExW(temporary, path, MOVEFILE_REPLACE_EXISTING | wait)) {
        const enum alr_disk_status status = alr_windows_disk_reason(GetLastError());
        /* The old file can be written, so another program that has it open gives this error too. */
        return status == ALR_DISK_DENIED && replace->exists ? ALR_DISK_BUSY : status;
    }
    replace->temporary[0] = '\0';
    return ALR_DISK_OK;
}

void alr_disk_replace_stop(struct alr_disk_replace *replace)
{
    wchar_t temporary[PATH_CHARS];
    if (replace->open) {
        (void)CloseHandle(replace->handle); /* The data is not necessary. */
        replace->open = false;
    }
    if (replace->temporary[0] != '\0' && !replace->deletes && alr_windows_wide(replace->temporary, temporary, PATH_CHARS)) {
        (void)DeleteFileW(temporary); /* The write already failed, and the caller reports it. */
    }
    replace->temporary[0] = '\0';
}
