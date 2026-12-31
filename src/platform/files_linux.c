#include "platform/files.h"

#include <errno.h>
#include <fcntl.h>
#include <stdio.h>
#include <string.h>
#include <sys/file.h>
#include <sys/stat.h>
#include <unistd.h>

#include "common/bytes.h"
#include "common/limits.h"
#include "platform/platform.h"

enum { FOLDER_MODE = 0700, FILE_MODE = 0600, LOCK_POLL_MS = 10 };

bool alr_path_join(const char *folder, const char *name, char *path, size_t size)
{
    const int length = snprintf(path, size, "%s/%s", folder, name);
    return length > 0 && (size_t)length < size;
}

bool alr_path_absolute(const char *path)
{
    return path[0] == '/';
}

bool alr_files_installed(char *path, size_t size)
{
    /* The files of root are already private. */
    const int length = snprintf(path, size, "/var/lib/alr");
    return length > 0 && (size_t)length < size;
}

bool alr_folder_create(const char *path)
{
    char part[ALR_MAX_PATH_BYTES];
    const size_t length = strlen(path);
    if (length == 0 || length >= sizeof part) {
        return false;
    }
    alr_copy(part, path, length + 1);
    for (size_t i = 1; i <= length; i++) {
        if (path[i] != '/' && path[i] != '\0') {
            continue;
        }
        part[i] = '\0';
        if (mkdir(part, FOLDER_MODE) != 0 && errno != EEXIST) {
            return false;
        }
        part[i] = path[i];
    }
    struct stat data;
    return stat(path, &data) == 0 && S_ISDIR(data.st_mode);
}

static bool read_all(int file, uint8_t *data, size_t size, size_t *done)
{
    *done = 0;
    while (*done < size) {
        const ssize_t part = read(file, data + *done, size - *done);
        if (part == 0) {
            return true;
        }
        if (part < 0 && errno != EINTR) {
            return false;
        }
        *done += part > 0 ? (size_t)part : 0;
    }
    uint8_t more = 0;
    return read(file, &more, 1) == 0;
}

enum alr_file_status alr_file_read(const char *path, uint8_t *data, size_t size, size_t *done)
{
    *done = 0;
    const int file = open(path, O_RDONLY | O_CLOEXEC);
    if (file == -1) {
        return errno == ENOENT ? ALR_FILE_MISSING : ALR_FILE_FAILED;
    }
    const bool complete = read_all(file, data, size, done);
    (void)close(file); /* Nothing was written, so no data can be lost. */
    return complete ? ALR_FILE_OK : ALR_FILE_FAILED;
}

static bool write_all(int file, const uint8_t *data, size_t size)
{
    size_t done = 0;
    while (done < size) {
        const ssize_t part = write(file, data + done, size - done);
        if (part < 0 && errno != EINTR) {
            return false;
        }
        done += part > 0 ? (size_t)part : 0;
    }
    return fsync(file) == 0;
}

bool alr_file_write(const char *path, const uint8_t *data, size_t size)
{
    char temporary[ALR_MAX_PATH_BYTES];
    const int length = snprintf(temporary, sizeof temporary, "%s.new", path);
    if (length <= 0 || (size_t)length >= sizeof temporary || !alr_file_remove(temporary)) {
        return false;
    }
    const int file = open(temporary, O_WRONLY | O_CREAT | O_EXCL | O_CLOEXEC, FILE_MODE);
    if (file == -1) {
        return false;
    }
    const bool written = write_all(file, data, size);
    if (close(file) != 0 || !written || rename(temporary, path) != 0) {
        (void)alr_file_remove(temporary); /* The write already failed, and the caller reports it. */
        return false;
    }
    return true;
}

bool alr_file_remove(const char *path)
{
    return unlink(path) == 0 || errno == ENOENT;
}

bool alr_file_lock(const char *path, uint32_t wait_ms, struct alr_lock *lock)
{
    lock->handle = NULL;
    lock->descriptor = open(path, O_RDWR | O_CREAT | O_CLOEXEC, FILE_MODE);
    if (lock->descriptor == -1) {
        return false;
    }
    const uint64_t end = alr_platform_now_ms() + wait_ms;
    while (flock(lock->descriptor, LOCK_EX | LOCK_NB) != 0) {
        if ((errno != EWOULDBLOCK && errno != EINTR) || alr_platform_now_ms() >= end) {
            alr_file_unlock(lock);
            return false;
        }
        alr_platform_sleep_ms(LOCK_POLL_MS);
    }
    return true;
}

void alr_file_unlock(struct alr_lock *lock)
{
    if (lock->descriptor != -1) {
        (void)close(lock->descriptor); /* It also ends the lock, and the file has no data. */
        lock->descriptor = -1;
    }
}
