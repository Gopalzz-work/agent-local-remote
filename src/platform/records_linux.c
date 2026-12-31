#include "platform/records.h"

#include <dirent.h>
#include <errno.h>
#include <fcntl.h>
#include <sys/stat.h>
#include <time.h>
#include <unistd.h>

enum { RECORD_MODE = 0600 };

static bool open_record(const char *path, int flags, struct alr_record *record)
{
    record->handle = NULL;
    record->descriptor = open(path, O_WRONLY | O_CREAT | O_APPEND | O_CLOEXEC | flags, RECORD_MODE);
    return record->descriptor != -1;
}

bool alr_record_create(const char *path, struct alr_record *record)
{
    return open_record(path, O_EXCL, record);
}

bool alr_record_append(const char *path, const uint8_t *data, size_t size)
{
    struct alr_record record;
    if (!open_record(path, O_NOFOLLOW, &record)) {
        return false;
    }
    const bool written = alr_record_write(&record, data, size);
    return alr_record_close(&record) && written;
}

bool alr_record_write(struct alr_record *record, const uint8_t *data, size_t size)
{
    size_t done = 0;
    while (done < size) {
        const ssize_t part = write(record->descriptor, data + done, size - done);
        if (part < 0 && errno != EINTR) {
            return false;
        }
        done += part > 0 ? (size_t)part : 0;
    }
    return true;
}

bool alr_record_close(struct alr_record *record)
{
    const bool closed = record->descriptor == -1 || close(record->descriptor) == 0;
    record->descriptor = -1;
    return closed;
}

void alr_records_remove_old(const char *folder, uint32_t seconds)
{
    DIR *list = opendir(folder);
    if (list == NULL) {
        return; /* Nothing was saved yet. */
    }
    const int descriptor = dirfd(list);
    if (descriptor < 0) {
        (void)closedir(list); /* It was only for reading. */
        return;
    }
    const time_t now = time(NULL);
    const int descriptor = dirfd(list);
    /* The programs have one thread. */
    const struct dirent *entry = readdir(list); /* NOLINT(concurrency-mt-unsafe) */
    while (entry != NULL && descriptor != -1) {
        struct stat data;
        if (fstatat(descriptor, entry->d_name, &data, AT_SYMLINK_NOFOLLOW) == 0 && S_ISREG(data.st_mode) &&
            now - data.st_mtime > (time_t)seconds) {
            (void)unlinkat(descriptor, entry->d_name, 0); /* The next call tries again. */
        }
        entry = readdir(list); /* NOLINT(concurrency-mt-unsafe) */
    }
    (void)closedir(list); /* It was only for reading. */
}

bool alr_record_time(char *text, size_t size)
{
    const time_t now = time(NULL);
    struct tm parts;
    return gmtime_r(&now, &parts) != NULL && strftime(text, size, "%Y-%m-%dT%H:%M:%SZ", &parts) > 0;
}

uint32_t alr_record_process(void)
{
    return (uint32_t)getpid();
}
