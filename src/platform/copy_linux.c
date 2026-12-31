#include "platform/copy.h"

#include <errno.h>
#include <fcntl.h>
#include <stdint.h>
#include <stdio.h>
#include <string.h>
#include <sys/stat.h>
#include <unistd.h>

#include "common/bytes.h"
#include "common/limits.h"
#include "platform/program_path.h"

enum { NORMAL_MODE = 0755 };

bool alr_copy_source(const char *name, char *path, size_t size)
{
    return alr_program_path(name, path, size);
}

bool alr_copy_exists(const char *path)
{
    return access(path, F_OK) == 0;
}

bool alr_copy_folder(const char *path)
{
    char part[ALR_MAX_PATH_BYTES];
    struct stat info;
    const size_t length = strlen(path);
    if (length == 0 || length >= sizeof part) {
        return false;
    }
    alr_copy(part, path, length + 1);
    /* An error is normal here: it occurs for each folder that exists. */
    for (size_t i = 1; i <= length; i++) {
        const char separator = part[i];
        if (separator == '/' || separator == '\0') {
            part[i] = '\0';
            (void)mkdir(part, NORMAL_MODE);
            part[i] = separator;
        }
    }
    return stat(path, &info) == 0 && S_ISDIR(info.st_mode);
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
    return true;
}

static bool copy_bytes(int from, int to)
{
    uint8_t data[ALR_BLOCK_BYTES];
    /* The end of the file ends the loop. */
    for (;;) {
        const ssize_t size = read(from, data, sizeof data);
        if (size == 0) {
            /* The mode of open depends on the umask. A USB drive can have no modes. */
            return (fchmod(to, NORMAL_MODE) == 0 || errno == EPERM) && fsync(to) == 0;
        }
        if ((size < 0 && errno != EINTR) || (size > 0 && !write_all(to, data, (size_t)size))) {
            return false;
        }
    }
}

enum alr_file_status alr_copy_file(const char *from, const char *to)
{
    char temporary[ALR_MAX_PATH_BYTES];
    const int length = snprintf(temporary, sizeof temporary, "%s.new", to);
    if (length <= 0 || (size_t)length >= sizeof temporary) {
        return ALR_FILE_FAILED;
    }
    const int input = open(from, O_RDONLY | O_CLOEXEC);
    if (input < 0) {
        return errno == ENOENT || errno == ENOTDIR ? ALR_FILE_MISSING : ALR_FILE_FAILED;
    }
    (void)unlink(temporary); /* A rest of an old copy. If it stays, the next line fails. */
    const int output = open(temporary, O_WRONLY | O_CREAT | O_EXCL | O_CLOEXEC, NORMAL_MODE);
    bool good = output >= 0 && copy_bytes(input, output);
    (void)close(input); /* It was only for reading. */
    good = output >= 0 && close(output) == 0 && good;
    if (!good || rename(temporary, to) != 0) {
        (void)unlink(temporary); /* The copy already failed, and the caller reports it. */
        return ALR_FILE_FAILED;
    }
    return ALR_FILE_OK;
}
