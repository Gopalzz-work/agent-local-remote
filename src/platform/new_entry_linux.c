#include "platform/new_entry.h"

#include <errno.h>
#include <string.h>
#include <sys/stat.h>

#include "common/bytes.h"
#include "platform/disk_linux.h"

enum { NEW_FOLDER_MODE = 0777, OWNER_BITS = 0700, PERMISSION_BITS = 0777 };

static enum alr_entry_kind kind_of(const struct stat *data)
{
    if (S_ISDIR(data->st_mode)) {
        return ALR_ENTRY_FOLDER;
    }
    if (S_ISLNK(data->st_mode)) {
        return ALR_ENTRY_LINK;
    }
    return S_ISREG(data->st_mode) ? ALR_ENTRY_FILE : ALR_ENTRY_SPECIAL;
}

/* Writes "<folder>/<name>". Returns the position of the name, or 0 if it does not fit. */
static size_t join(char *path, size_t folder, const char *name)
{
    const size_t start = folder + (folder > 0 && path[folder - 1] == '/' ? 0 : 1);
    const size_t length = strlen(name);
    if (start + length >= ALR_MAX_FILE_PATH_BYTES) {
        return 0;
    }
    path[start - 1] = '/';
    alr_copy(path + start, name, length + 1);
    return start;
}

enum alr_disk_status alr_new_entry(const char *folder, const char *name, char path[ALR_MAX_FILE_PATH_BYTES],
                                   bool *exists, enum alr_entry_kind *kind)
{
    struct stat data;
    const size_t length = strlen(folder);
    *exists = false;
    if (name[0] == '\0' || strcmp(name, ".") == 0 || strcmp(name, "..") == 0 || strchr(name, '/') != NULL) {
        return ALR_DISK_NAME;
    }
    if (length == 0 || length >= ALR_MAX_FILE_PATH_BYTES) {
        return ALR_DISK_BAD_PATH;
    }
    alr_copy(path, folder, length + 1);
    if (join(path, length, name) == 0) {
        return ALR_DISK_BAD_PATH;
    }
    if (lstat(path, &data) != 0) {
        return errno == ENOENT ? ALR_DISK_OK : alr_linux_disk_reason(errno);
    }
    *exists = true;
    *kind = kind_of(&data);
    return *kind == ALR_ENTRY_LINK ? ALR_DISK_LINK : ALR_DISK_OK;
}

enum alr_disk_status alr_new_folder(const char *path, uint32_t mode, bool *made)
{
    char folder[ALR_MAX_FILE_PATH_BYTES];
    struct stat data;
    size_t length = strlen(path);
    *made = false;
    if (length == 0 || length >= sizeof folder) {
        return ALR_DISK_BAD_PATH;
    }
    alr_copy(folder, path, length + 1);
    while (length > 1 && folder[length - 1] == '/') {
        length--;
        folder[length] = '\0';
    }
    if (stat(folder, &data) == 0) {
        return S_ISDIR(data.st_mode) ? ALR_DISK_OK : ALR_DISK_NOT_FOLDER;
    }
    const enum alr_disk_status status = alr_linux_create_folders(folder);
    if (status != ALR_DISK_OK) {
        return status;
    }
    const bool exact = mode <= (uint32_t)PERMISSION_BITS;
    const mode_t first = exact ? (mode_t)(mode | (uint32_t)OWNER_BITS) : (mode_t)NEW_FOLDER_MODE;
    if (mkdir(folder, first) != 0 || (exact && chmod(folder, first) != 0)) {
        return alr_linux_disk_reason(errno);
    }
    *made = true;
    return ALR_DISK_OK;
}

enum alr_disk_status alr_new_folder_finish(const char *path, uint32_t mode)
{
    const bool exact = mode <= (uint32_t)PERMISSION_BITS;
    return !exact || chmod(path, (mode_t)mode) == 0 ? ALR_DISK_OK : alr_linux_disk_reason(errno);
}
