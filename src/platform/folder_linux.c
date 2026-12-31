#include "platform/folder.h"

#include <assert.h>
#include <errno.h>
#include <fcntl.h>
#include <linux/openat2.h>
#include <limits.h>
#include <stdio.h>
#include <string.h>
#include <sys/stat.h>
#include <sys/syscall.h>
#include <sys/vfs.h>
#include <unistd.h>

#include "common/bytes.h"
#include "platform/disk_linux.h"

_Static_assert(sizeof(((struct alr_folder *)0)->name) > NAME_MAX, "each name must fit");

/* struct linux_dirent64 of the kernel. The system libraries have no common type for it. */
enum { SIZE_OFFSET = 16, TYPE_OFFSET = 18, NAME_OFFSET = 19, NO_REPLACE = 1 };

/* File systems with files that Linux calculates: proc, sysfs, cgroup, cgroup2, debugfs, tracefs, securityfs,
 * bpf, pstore, configfs, efivarfs. A search there does not end or has side effects. The numbers are in
 * statfs(2). */
static const uint32_t calculated_systems[] = {0x9fa0U,     0x62656572U, 0x27e0ebU,   0x63677270U, 0x64626720U, 0x74726163U,
                                              0x73636673U, 0xcafe4a11U, 0x6165676cU, 0x62656570U, 0xde5e81e4U};

bool alr_folder_windows_names(void)
{
    return false;
}

static const char *name_of(const struct alr_folder *folder)
{
    return (const char *)folder->name;
}

static void set_name(struct alr_folder *folder, const char *name, size_t length)
{
    assert(length < sizeof folder->name);
    char *own = (char *)folder->name;
    alr_copy(own, name, length);
    own[length] = '\0';
    folder->name_size = length;
}

static enum alr_entry_kind kind_of(mode_t mode)
{
    if (S_ISREG(mode)) {
        return ALR_ENTRY_FILE;
    }
    if (S_ISDIR(mode)) {
        return ALR_ENTRY_FOLDER;
    }
    return S_ISLNK(mode) ? ALR_ENTRY_LINK : ALR_ENTRY_SPECIAL;
}

/* Takes the descriptor. */
static enum alr_disk_status take(struct alr_folder *folder, int descriptor)
{
    struct stat data;
    folder->handle = NULL;
    folder->open = false;
    folder->started = false;
    folder->next = 0;
    folder->used = 0;
    set_name(folder, "", 0);
    if (descriptor == -1) {
        return alr_linux_disk_reason(errno);
    }
    if (fstat(descriptor, &data) != 0) {
        const int error = errno;
        (void)close(descriptor); /* Nothing was written, so no data can be lost. */
        return alr_linux_disk_reason(error);
    }
    folder->descriptor = descriptor;
    folder->volume = (uint64_t)data.st_dev;
    folder->open = true;
    return ALR_DISK_OK;
}

enum alr_disk_status alr_folder_open(const char *path, struct alr_folder *folder)
{
    struct stat data;
    const enum alr_disk_status status = take(folder, open(path, O_RDONLY | O_DIRECTORY | O_CLOEXEC | O_NONBLOCK));
    if (status == ALR_DISK_MISSING && stat(path, &data) == 0) {
        return ALR_DISK_NOT_FOLDER;
    }
    return status;
}

/* Copies a path without the separators at its end. A link with a separator after it means the folder of the
 * link, and that is not the entry. */
static bool trim(const char *path, char result[ALR_MAX_FILE_PATH_BYTES], size_t *length)
{
    *length = strlen(path);
    while (*length > 0 && path[*length - 1] == '/') {
        (*length)--;
    }
    if (*length == 0 || *length >= ALR_MAX_FILE_PATH_BYTES) {
        return false;
    }
    alr_copy(result, path, *length);
    result[*length] = '\0';
    return true;
}

enum alr_disk_status alr_folder_open_above(const char *path, struct alr_folder *folder, struct alr_entry *entry)
{
    char text[ALR_MAX_FILE_PATH_BYTES];
    size_t length = 0;
    folder->open = false;
    if (!trim(path, text, &length)) {
        return ALR_DISK_BAD_PATH;
    }
    char *slash = strrchr(text, '/');
    const char *name = slash == NULL ? text : slash + 1;
    const size_t name_length = strlen(name);
    if (name_length > NAME_MAX || strcmp(name, ".") == 0 || strcmp(name, "..") == 0) {
        return ALR_DISK_BAD_PATH;
    }
    alr_copy(entry->name, name, name_length + 1);
    if (slash != NULL) {
        slash[1] = '\0';
    }
    /* O_PATH: the person can delete an entry in a folder that he cannot list. */
    const enum alr_disk_status status = take(folder, open(slash == NULL ? "." : text, O_PATH | O_DIRECTORY | O_CLOEXEC));
    if (status != ALR_DISK_OK) {
        return status;
    }
    set_name(folder, entry->name, name_length);
    entry->detailed = false;
    const enum alr_disk_status found = alr_folder_details(folder, entry);
    if (found != ALR_DISK_OK) {
        alr_folder_close(folder);
    }
    return found;
}

uint32_t alr_folder_mode(const struct alr_folder *folder)
{
    enum { PERMISSION_BITS = 0777 };
    struct stat data;
    return fstat(folder->descriptor, &data) == 0 ? (uint32_t)data.st_mode & (uint32_t)PERMISSION_BITS
                                                 : ALR_DISK_MODE_DEFAULT;
}

void alr_folder_close(struct alr_folder *folder)
{
    if (folder->open) {
        (void)close(folder->descriptor); /* Nothing was written, so no data can be lost. */
    }
    folder->open = false;
}

/* Reads the next names into <data>. */
static enum alr_disk_status fill(struct alr_folder *folder)
{
    const long size = syscall(SYS_getdents64, folder->descriptor, folder->data, sizeof folder->data);
    folder->next = 0;
    folder->used = 0;
    if (size < 0) {
        /* A folder that was deleted gives ENOENT. It has no entries. */
        return errno == ENOENT ? ALR_DISK_OK : alr_linux_disk_reason(errno);
    }
    folder->used = (size_t)size;
    return ALR_DISK_OK;
}

static enum alr_disk_status kind_from(struct alr_folder *folder, uint8_t type, enum alr_entry_kind *kind)
{
    /* The values of d_type are the file type bits of a mode. */
    enum { TYPE_SHIFT = 12 };
    *kind = kind_of((mode_t)type << TYPE_SHIFT);
    if (type != 0) {
        return ALR_DISK_OK;
    }
    /* Some file systems do not tell the type. */
    struct stat data;
    if (fstatat(folder->descriptor, name_of(folder), &data, AT_SYMLINK_NOFOLLOW) != 0) {
        return alr_linux_disk_reason(errno);
    }
    *kind = kind_of(data.st_mode);
    return ALR_DISK_OK;
}

enum alr_disk_status alr_folder_next(struct alr_folder *folder, struct alr_entry *entry, bool *found)
{
    assert(folder->open);
    *found = false;
    /* Each pass takes one name or ends. "." and ".." and a file that was deleted are not entries. */
    while (!*found) {
        if (folder->next == folder->used) {
            const enum alr_disk_status status = fill(folder);
            if (status != ALR_DISK_OK || folder->used == 0) {
                return status;
            }
        }
        const uint8_t *item = (const uint8_t *)folder->data + folder->next;
        uint16_t size = 0;
        alr_copy(&size, item + SIZE_OFFSET, sizeof size);
        if (size <= NAME_OFFSET || size > folder->used - folder->next) {
            return ALR_DISK_FAILED; /* The driver of the volume is damaged. */
        }
        const char *name = (const char *)item + NAME_OFFSET;
        const size_t length = strnlen(name, size - (size_t)NAME_OFFSET);
        folder->next += size;
        if (strcmp(name, ".") == 0 || strcmp(name, "..") == 0 || length >= sizeof folder->name) {
            continue;
        }
        set_name(folder, name, length);
        entry->detailed = false;
        alr_copy(entry->name, name, length + 1);
        const enum alr_disk_status status = kind_from(folder, item[TYPE_OFFSET], &entry->kind);
        if (status != ALR_DISK_OK && status != ALR_DISK_MISSING) {
            return status;
        }
        *found = status == ALR_DISK_OK;
    }
    return ALR_DISK_OK;
}

enum alr_disk_status alr_folder_rewind(struct alr_folder *folder)
{
    folder->next = 0;
    folder->used = 0;
    return lseek(folder->descriptor, 0, SEEK_SET) == 0 ? ALR_DISK_OK : alr_linux_disk_reason(errno);
}

enum alr_disk_status alr_folder_details(struct alr_folder *folder, struct alr_entry *entry)
{
    struct stat data;
    if (entry->detailed) {
        return ALR_DISK_OK;
    }
    if (fstatat(folder->descriptor, name_of(folder), &data, AT_SYMLINK_NOFOLLOW) != 0) {
        return alr_linux_disk_reason(errno);
    }
    entry->detailed = true;
    entry->kind = kind_of(data.st_mode);
    entry->size = (uint64_t)data.st_size;
    entry->modified = (int64_t)data.st_mtim.tv_sec;
    return ALR_DISK_OK;
}

static bool is_calculated(int descriptor)
{
    struct statfs data;
    if (fstatfs(descriptor, &data) != 0) {
        return false;
    }
    for (size_t i = 0; i < sizeof calculated_systems / sizeof calculated_systems[0]; i++) {
        if ((uint32_t)data.f_type == calculated_systems[i]) {
            return true;
        }
    }
    return false;
}

/* Opens the current entry, if it is a real folder. For a deletion, the kernel also refuses a mounted folder. A
 * comparison of the disks is not sufficient, because a bind mount can show a folder of the same disk. */
static int open_child(const struct alr_folder *folder, enum alr_folder_use use)
{
    const int flags = O_RDONLY | O_DIRECTORY | O_NOFOLLOW | O_CLOEXEC | O_NONBLOCK;
    if (use == ALR_FOLDER_DELETE) {
        const struct open_how how = {.flags = (uint64_t)(uint32_t)flags,
                                     .resolve = RESOLVE_NO_XDEV | RESOLVE_NO_SYMLINKS};
        const long descriptor = syscall(SYS_openat2, folder->descriptor, name_of(folder), &how, sizeof how);
        /* Linux before 5.6 and some containers do not have this call. */
        if (descriptor >= 0 || (errno != ENOSYS && errno != EPERM)) {
            return (int)descriptor;
        }
    }
    return openat(folder->descriptor, name_of(folder), flags);
}

enum alr_disk_status alr_folder_enter(struct alr_folder *folder, enum alr_folder_use use, struct alr_folder *child)
{
    assert(folder->open);
    /* O_NOFOLLOW: a link that replaced the folder gives an error. */
    const int descriptor = open_child(folder, use);
    if (descriptor == -1 && (errno == ENOTDIR || errno == ELOOP)) {
        return ALR_DISK_CHANGED;
    }
    if (descriptor == -1 && errno == EXDEV) {
        return ALR_DISK_MOUNT;
    }
    enum alr_disk_status status = take(child, descriptor);
    if (status == ALR_DISK_OK && child->volume != folder->volume) {
        if (use == ALR_FOLDER_DELETE) {
            status = ALR_DISK_MOUNT;
        } else if (is_calculated(child->descriptor)) {
            status = ALR_DISK_SPECIAL;
        }
        if (status != ALR_DISK_OK) {
            alr_folder_close(child);
        }
    }
    return status;
}

enum alr_disk_status alr_folder_open_file(struct alr_folder *folder, struct alr_disk_file *file)
{
    *file = (struct alr_disk_file){.descriptor = -1};
    const int descriptor = openat(folder->descriptor, name_of(folder),
                                  O_RDONLY | O_NOFOLLOW | O_CLOEXEC | O_NONBLOCK | O_NOCTTY);
    return descriptor == -1 ? alr_linux_disk_reason(errno) : alr_linux_disk_take(descriptor, file);
}

enum alr_disk_status alr_folder_remove(struct alr_folder *folder)
{
    return unlinkat(folder->descriptor, name_of(folder), 0) == 0 ? ALR_DISK_OK : alr_linux_disk_reason(errno);
}

enum alr_disk_status alr_folder_remove_entered(struct alr_folder *folder, struct alr_folder *child)
{
    /* This deletes only an empty folder. So nothing is lost if another program put another folder there. */
    if (unlinkat(folder->descriptor, name_of(folder), AT_REMOVEDIR) != 0) {
        return errno == ENOTEMPTY || errno == EEXIST ? ALR_DISK_NOT_EMPTY : alr_linux_disk_reason(errno);
    }
    alr_folder_close(child);
    return ALR_DISK_OK;
}

static bool is_folder(const char *path)
{
    struct stat data;
    return lstat(path, &data) == 0 && S_ISDIR(data.st_mode);
}

static enum alr_disk_status move_reason(int error)
{
    switch (error) {
    case EEXIST:
    case ENOTEMPTY:
    case EISDIR:
        return ALR_DISK_EXISTS;
    case EXDEV:
        return ALR_DISK_OTHER_DISK;
    case EINVAL:
        return ALR_DISK_INSIDE;
    default:
        return alr_linux_disk_reason(error);
    }
}

enum alr_disk_status alr_disk_move(const char *from, const char *to, bool replace)
{
    char old_path[ALR_MAX_FILE_PATH_BYTES];
    char new_path[ALR_MAX_FILE_PATH_BYTES];
    size_t length = 0;
    struct stat data;
    if (!trim(from, old_path, &length) || !trim(to, new_path, &length)) {
        return ALR_DISK_BAD_PATH;
    }
    if (replace && !is_folder(old_path) && !is_folder(new_path)) {
        return rename(old_path, new_path) == 0 ? ALR_DISK_OK : move_reason(errno);
    }
    if (syscall(SYS_renameat2, AT_FDCWD, old_path, AT_FDCWD, new_path, NO_REPLACE) == 0) {
        return ALR_DISK_OK;
    }
    if (errno != EINVAL && errno != ENOSYS) {
        return move_reason(errno);
    }
    /* Some file systems cannot do the check and the move in one step. */
    if (lstat(new_path, &data) == 0) {
        return ALR_DISK_EXISTS;
    }
    return rename(old_path, new_path) == 0 ? ALR_DISK_OK : move_reason(errno);
}
