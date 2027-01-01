#include "platform/disk.h"

#include <assert.h>
#include <errno.h>
#include <fcntl.h>
#include <limits.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include <sys/xattr.h>
#include <unistd.h>

#include "common/bytes.h"
#include "platform/disk_linux.h"
#include "platform/files.h"
#include "platform/linux_common.h"
#include "platform/platform.h"

/* realpath writes up to PATH_MAX bytes. */
_Static_assert(ALR_MAX_FILE_PATH_BYTES >= PATH_MAX, "a resolved path must fit");

enum {
    PRIVATE_MODE = 0600,
    NEW_FILE_MODE = 0666,
    NEW_FOLDER_MODE = 0777,
    EXECUTE_BITS = 0111,
    PERMISSION_BITS = 0777,
    MODE_BITS = 07777,
    ACL_BYTES = 4096,
    DESCRIPTOR_PATH_BYTES = 32
};

static const char access_list[] = "system.posix_acl_access";

enum alr_disk_status alr_linux_disk_reason(int error)
{
    switch (error) {
    case ENOENT:
    case ENOTDIR:
        return ALR_DISK_MISSING;
    case EACCES:
    case EPERM:
    case EROFS:
        return ALR_DISK_DENIED;
    case EBUSY:
    case ETXTBSY:
        return ALR_DISK_BUSY;
    case ENOSPC:
    case EDQUOT:
    case EFBIG:
        return ALR_DISK_FULL;
    case EISDIR:
        return ALR_DISK_FOLDER;
    case ENXIO:
        return ALR_DISK_SPECIAL;
    case ENAMETOOLONG:
    case ELOOP:
    case EINVAL:
        return ALR_DISK_BAD_PATH;
    default:
        return ALR_DISK_FAILED;
    }
}

static uint64_t nanoseconds(const struct timespec *time)
{
    return (uint64_t)time->tv_sec * UINT64_C(1000000000) + (uint64_t)time->tv_nsec;
}

static struct alr_disk_stamp stamp_of(const struct stat *data)
{
    return (struct alr_disk_stamp){.volume = (uint64_t)data->st_dev,
                                   .file = (uint64_t)data->st_ino,
                                   .size = (uint64_t)data->st_size,
                                   .time = nanoseconds(&data->st_mtim),
                                   .change = nanoseconds(&data->st_ctim)};
}

static enum alr_disk_status kind_of(const struct stat *data)
{
    if (S_ISDIR(data->st_mode)) {
        return ALR_DISK_FOLDER;
    }
    return S_ISREG(data->st_mode) ? ALR_DISK_OK : ALR_DISK_SPECIAL;
}

enum alr_disk_status alr_disk_open(const char *path, struct alr_disk_file *file)
{
    *file = (struct alr_disk_file){.descriptor = -1};
    /* O_NONBLOCK: a pipe with no writer must not stop the process. It has no effect on a normal file. */
    const int descriptor = open(path, O_RDONLY | O_CLOEXEC | O_NONBLOCK | O_NOCTTY);
    return descriptor == -1 ? alr_linux_disk_reason(errno) : alr_linux_disk_take(descriptor, file);
}

enum alr_disk_status alr_linux_disk_take(int descriptor, struct alr_disk_file *file)
{
    *file = (struct alr_disk_file){.descriptor = -1};
    struct stat data;
    const enum alr_disk_status status = fstat(descriptor, &data) == 0 ? kind_of(&data) : alr_linux_disk_reason(errno);
    if (status != ALR_DISK_OK) {
        (void)close(descriptor); /* Nothing was written, so no data can be lost. */
        return status;
    }
    file->descriptor = descriptor;
    file->open = true;
    file->mode = (uint32_t)data.st_mode & (uint32_t)PERMISSION_BITS;
    file->stamp = stamp_of(&data);
    return ALR_DISK_OK;
}

enum alr_disk_status alr_disk_open_input(struct alr_disk_file *file)
{
    *file = (struct alr_disk_file){.descriptor = STDIN_FILENO, .open = true};
    return ALR_DISK_OK;
}

enum alr_disk_status alr_disk_read(struct alr_disk_file *file, uint8_t *data, size_t size, size_t *done)
{
    assert(file->open);
    *done = 0;
    ssize_t part = read(file->descriptor, data, size);
    while (part < 0 && errno == EINTR) {
        part = read(file->descriptor, data, size);
    }
    if (part < 0) {
        return alr_linux_disk_reason(errno);
    }
    *done = (size_t)part;
    return ALR_DISK_OK;
}

void alr_disk_close(struct alr_disk_file *file)
{
    if (file->open) {
        (void)close(file->descriptor); /* Nothing was written, so no data can be lost. */
    }
    *file = (struct alr_disk_file){.descriptor = -1};
}

enum alr_disk_status alr_linux_create_folders(const char *path)
{
    char part[ALR_MAX_FILE_PATH_BYTES];
    const size_t length = strlen(path);
    if (length >= sizeof part) {
        return ALR_DISK_BAD_PATH;
    }
    alr_copy(part, path, length + 1);
    for (size_t i = 1; i < length; i++) {
        if (path[i] != '/') {
            continue;
        }
        part[i] = '\0';
        if (mkdir(part, NEW_FOLDER_MODE) != 0 && errno != EEXIST) {
            struct stat data;
            const int error = errno;
            /* A folder that exists can give another error, for example on a read-only volume. */
            if (stat(part, &data) != 0 || !S_ISDIR(data.st_mode)) {
                return alr_linux_disk_reason(error);
            }
        }
        part[i] = '/';
    }
    return ALR_DISK_OK;
}

/* Finds the real path of a file that does not exist. */
static enum alr_disk_status resolve_new(const char *path, char *result)
{
    char folder[ALR_MAX_FILE_PATH_BYTES];
    struct stat data;
    if (lstat(path, &data) == 0) {
        return ALR_DISK_MISSING; /* A link to a file that does not exist. */
    }
    const enum alr_disk_status status = alr_linux_create_folders(path);
    if (status != ALR_DISK_OK) {
        return status;
    }
    const char *slash = strrchr(path, '/');
    const char *name = slash == NULL ? path : slash + 1;
    if (*name == '\0') {
        return ALR_DISK_FOLDER;
    }
    const size_t length = slash == NULL ? 0 : (size_t)(slash - path) + 1;
    alr_copy(folder, path, length);
    folder[length] = '\0';
    if (realpath(length == 0 ? "." : folder, result) == NULL) {
        return alr_linux_disk_reason(errno);
    }
    const size_t used = strlen(result);
    const int added = snprintf(result + used, ALR_MAX_FILE_PATH_BYTES - used, "/%s", name);
    return added > 0 && (size_t)added < ALR_MAX_FILE_PATH_BYTES - used ? ALR_DISK_OK : ALR_DISK_BAD_PATH;
}

/* Each step of a replacement uses the descriptor of the folder and never the path again. Another program can change a folder
 * in the path to a link at each moment, and with root rights the file would then go to another folder. */
static enum alr_disk_status open_folder(struct alr_disk_replace *replace)
{
    char folder[ALR_MAX_FILE_PATH_BYTES];
    const char *slash = strrchr(replace->path, '/');
    if (slash == NULL) {
        return ALR_DISK_BAD_PATH;
    }
    const size_t length = slash == replace->path ? 1 : (size_t)(slash - replace->path);
    alr_copy(folder, replace->path, length);
    folder[length] = '\0';
    replace->folder = open(folder, O_PATH | O_DIRECTORY | O_NOFOLLOW | O_CLOEXEC);
    replace->folder_open = replace->folder != -1;
    return replace->folder_open ? ALR_DISK_OK : alr_linux_disk_reason(errno);
}

static void close_folder(struct alr_disk_replace *replace)
{
    if (replace->folder_open) {
        (void)close(replace->folder); /* It was only for the names in it. */
        replace->folder_open = false;
    }
}

/* The name of the file in its folder. */
static const char *name_of(const struct alr_disk_replace *replace)
{
    const char *slash = strrchr(replace->path, '/');
    const char *name = slash == NULL ? replace->path : slash + 1;
    return *name == '\0' ? "." : name; /* The path "/". */
}

/* A path to an open file, for the functions that do not take its descriptor. */
static void descriptor_path(int descriptor, char path[DESCRIPTOR_PATH_BYTES])
{
    (void)snprintf(path, DESCRIPTOR_PATH_BYTES, "/proc/self/fd/%d", descriptor); /* It always fits. */
}

/* Gives the new file the owner of the old one and its own permissions, before it has data. */
static enum alr_disk_status copy_rights(int old_file, const struct stat *old, uint32_t mode, int file)
{
    struct stat now;
    if (fstat(file, &now) != 0) {
        return alr_linux_disk_reason(errno);
    }
    if ((now.st_uid != old->st_uid || now.st_gid != old->st_gid) && fchown(file, old->st_uid, old->st_gid) != 0) {
        return ALR_DISK_RIGHTS;
    }
    /* A new owner removes the set-user-ID bit, so the mode comes second. */
    if (fchmod(file, (mode_t)mode) != 0) {
        return ALR_DISK_RIGHTS;
    }
    char path[DESCRIPTOR_PATH_BYTES];
    char list[ACL_BYTES];
    descriptor_path(old_file, path);
    const ssize_t size = getxattr(path, access_list, list, sizeof list);
    if (size < 0) {
        return errno == ENODATA || errno == ENOTSUP ? ALR_DISK_OK : ALR_DISK_RIGHTS;
    }
    return fsetxattr(file, access_list, list, (size_t)size, 0) == 0 ? ALR_DISK_OK : ALR_DISK_RIGHTS;
}

/* Finds a name for the temporary file. It is short, because the name of the old file can have the full length. */
static void set_temporary(struct alr_disk_replace *replace)
{
    static uint32_t counter;
    counter++;
    (void)snprintf(replace->temporary, sizeof replace->temporary, ".alr-%lx-%lx-%x.tmp", (unsigned long)getpid(),
                   (unsigned long)alr_platform_now_ms(), (unsigned)counter); /* It always fits. */
}

/* Linux before 6.0 does not use the umask for a file without a name on some volumes. An access list of the folder has
 * priority over the umask. */
static bool use_mask(int file)
{
    struct stat data;
    const mode_t mask = umask(0);
    (void)umask(mask); /* It returns the mask that this function set. */
    if (fstat(file, &data) != 0) {
        return false;
    }
    return (data.st_mode & mask) == 0 || fgetxattr(file, access_list, NULL, 0) >= 0 ||
           fchmod(file, data.st_mode & (mode_t)MODE_BITS & ~mask) == 0;
}

/* Makes a file without a name in the folder. The system deletes it if the process ends before the commit. False: the
 * volume does not permit it, for example NFS or FAT. */
static bool create_unnamed(struct alr_disk_replace *replace, mode_t mode)
{
    const int file = openat(replace->folder, ".", O_TMPFILE | O_WRONLY | O_CLOEXEC, mode);
    if (file == -1) {
        return false;
    }
    if (!use_mask(file)) {
        (void)close(file); /* It has no data. */
        return false;
    }
    replace->descriptor = file;
    replace->open = true;
    return true;
}

/* Gives a name to the file of create_unnamed. Linux cannot put it in the place of the old file in one step. */
static enum alr_disk_status name_file(struct alr_disk_replace *replace)
{
    char file[DESCRIPTOR_PATH_BYTES];
    descriptor_path(replace->descriptor, file);
    for (int i = 0; i < ALR_TEMPORARY_NAME_TRIES; i++) {
        set_temporary(replace);
        if (linkat(AT_FDCWD, file, replace->folder, replace->temporary, AT_SYMLINK_FOLLOW) == 0) {
            return ALR_DISK_OK;
        }
        const int error = errno;
        replace->temporary[0] = '\0'; /* This file belongs to another program. */
        if (error != EEXIST) {
            return alr_linux_disk_reason(error);
        }
    }
    return ALR_DISK_FAILED;
}

static enum alr_disk_status create_temporary(struct alr_disk_replace *replace, mode_t mode)
{
    if (create_unnamed(replace, mode)) {
        return ALR_DISK_OK;
    }
    for (int i = 0; i < ALR_TEMPORARY_NAME_TRIES; i++) {
        set_temporary(replace);
        replace->descriptor =
            openat(replace->folder, replace->temporary, O_WRONLY | O_CREAT | O_EXCL | O_CLOEXEC | O_NOFOLLOW, mode);
        if (replace->descriptor != -1) {
            replace->open = true;
            return ALR_DISK_OK;
        }
        const int error = errno;
        replace->temporary[0] = '\0'; /* This file belongs to another program. */
        if (error != EEXIST) {
            return alr_linux_disk_reason(error);
        }
    }
    return ALR_DISK_FAILED;
}

enum alr_disk_status alr_disk_replace_start(const char *path, struct alr_disk_replace *replace)
{
    return alr_disk_replace_start_mode(path, ALR_DISK_MODE_DEFAULT, replace);
}

/* The permissions of the new version of an old file. */
static uint32_t next_mode(uint32_t old, uint32_t mode)
{
    if (mode == ALR_DISK_MODE_DEFAULT) {
        return old & (uint32_t)MODE_BITS;
    }
    if (mode == ALR_DISK_MODE_EXECUTE) {
        return (old | ((old >> 2U) & (uint32_t)EXECUTE_BITS)) & (uint32_t)MODE_BITS;
    }
    return mode & (uint32_t)PERMISSION_BITS;
}

/* Makes the new version of an old file. <old_file> has no access to the data, so a file that nobody can read works too. */
static enum alr_disk_status start_old(struct alr_disk_replace *replace, int old_file, uint32_t mode)
{
    const bool exact = mode != ALR_DISK_MODE_DEFAULT && mode != ALR_DISK_MODE_EXECUTE;
    struct stat old;
    if (fstat(old_file, &old) != 0) {
        return alr_linux_disk_reason(errno);
    }
    enum alr_disk_status status = kind_of(&old);
    /* A folder can permit a new file while the old one is read-only. */
    if (status == ALR_DISK_OK && !exact && faccessat(replace->folder, name_of(replace), W_OK, AT_EACCESS) != 0) {
        status = alr_linux_disk_reason(errno);
    }
    if (status == ALR_DISK_OK) {
        replace->exists = true;
        replace->set_mode = true;
        replace->mode = next_mode((uint32_t)old.st_mode, mode);
        status = create_temporary(replace, PRIVATE_MODE);
    }
    return status == ALR_DISK_OK ? copy_rights(old_file, &old, replace->mode, replace->descriptor) : status;
}

enum alr_disk_status alr_disk_replace_start_mode(const char *path, uint32_t mode, struct alr_disk_replace *replace)
{
    const bool exact = mode != ALR_DISK_MODE_DEFAULT && mode != ALR_DISK_MODE_EXECUTE;
    replace->open = false;
    replace->folder_open = false;
    replace->folder = -1;
    replace->exists = false;
    replace->no_wait = false;
    replace->set_mode = exact;
    replace->mode = next_mode(0, mode);
    replace->expected = false;
    replace->descriptor = -1;
    replace->temporary[0] = '\0';
    const bool found = realpath(path, replace->path) != NULL;
    enum alr_disk_status status = ALR_DISK_OK;
    if (!found) {
        status = errno == ENOENT ? resolve_new(path, replace->path) : alr_linux_disk_reason(errno);
    }
    if (status == ALR_DISK_OK) {
        status = open_folder(replace);
    }
    if (status != ALR_DISK_OK || replace->folder < 0) {
        return status;
    }
    if (!found) {
        const mode_t first = mode == ALR_DISK_MODE_EXECUTE ? PERMISSION_BITS : NEW_FILE_MODE;
        return create_temporary(replace, exact ? PRIVATE_MODE : first);
    }
    const int old_file = openat(replace->folder, name_of(replace), O_PATH | O_NOFOLLOW | O_CLOEXEC);
    if (old_file == -1) {
        return alr_linux_disk_reason(errno);
    }
    status = start_old(replace, old_file, mode);
    (void)close(old_file); /* Nothing was written. */
    return status;
}

void alr_disk_replace_expect(struct alr_disk_replace *replace, const struct alr_disk_stamp *stamp)
{
    replace->stamp = *stamp;
    replace->expected = true;
}

enum alr_disk_status alr_disk_replace_write(struct alr_disk_replace *replace, const uint8_t *data, size_t size)
{
    assert(replace->open);
    return alr_linux_write_all(replace->descriptor, data, size) ? ALR_DISK_OK : alr_linux_disk_reason(errno);
}

enum alr_disk_status alr_disk_replace_save(struct alr_disk_replace *replace)
{
    assert(replace->open);
    return fdatasync(replace->descriptor) == 0 ? ALR_DISK_OK : alr_linux_disk_reason(errno);
}

static bool is_expected(const struct alr_disk_replace *replace)
{
    struct stat data;
    if (fstatat(replace->folder, name_of(replace), &data, AT_SYMLINK_NOFOLLOW) != 0) {
        return false;
    }
    const struct alr_disk_stamp now = stamp_of(&data);
    const struct alr_disk_stamp *old = &replace->stamp;
    return now.volume == old->volume && now.file == old->file && now.size == old->size &&
           now.time == old->time && now.change == old->change;
}

enum alr_disk_status alr_disk_replace_commit(struct alr_disk_replace *replace)
{
    if (replace->open) {
        /* A write removes the set-user-ID bit, so the mode is set again. Without fsync, a power failure can
         * leave an empty file at the path. */
        const bool saved = (!replace->set_mode || fchmod(replace->descriptor, (mode_t)replace->mode) == 0) &&
                           (replace->no_wait || fsync(replace->descriptor) == 0);
        const int error = errno;
        const enum alr_disk_status named =
            saved && replace->temporary[0] == '\0' ? name_file(replace) : ALR_DISK_OK;
        const bool closed = close(replace->descriptor) == 0;
        replace->open = false;
        if (!saved || !closed) {
            return alr_linux_disk_reason(saved ? errno : error);
        }
        if (named != ALR_DISK_OK) {
            return named;
        }
    }
    if (replace->expected && !is_expected(replace)) {
        return ALR_DISK_CHANGED;
    }
    if (renameat(replace->folder, replace->temporary, replace->folder, name_of(replace)) != 0) {
        return alr_linux_disk_reason(errno);
    }
    replace->temporary[0] = '\0';
    close_folder(replace);
    return ALR_DISK_OK;
}

void alr_disk_replace_stop(struct alr_disk_replace *replace)
{
    if (replace->open) {
        (void)close(replace->descriptor); /* The data is not necessary. */
        replace->open = false;
    }
    if (replace->temporary[0] != '\0') {
        /* The write already failed, and the caller reports it. */
        (void)unlinkat(replace->folder, replace->temporary, 0);
        replace->temporary[0] = '\0';
    }
    close_folder(replace);
}
