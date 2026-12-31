#include "platform/store.h"

#include <dirent.h>
#include <errno.h>
#include <fcntl.h>
#include <string.h>
#include <sys/stat.h>
#include <unistd.h>

#include "common/limits.h"

enum { FILE_MODE = 0600 };

bool alr_store_create(const char *path, struct alr_store *store)
{
    store->handle = NULL;
    store->descriptor = open(path, O_WRONLY | O_CREAT | O_TRUNC | O_CLOEXEC, FILE_MODE);
    return store->descriptor != -1;
}

bool alr_store_add(struct alr_store *store, const uint8_t *data, size_t size)
{
    size_t done = 0;
    while (done < size) {
        const ssize_t part = write(store->descriptor, data + done, size - done);
        if (part < 0 && errno != EINTR) {
            return false;
        }
        done += part > 0 ? (size_t)part : 0;
    }
    return true;
}

void alr_store_close(struct alr_store *store)
{
    if (store->descriptor != -1) {
        (void)close(store->descriptor); /* Each write was checked. */
        store->descriptor = -1;
    }
}

enum alr_file_status alr_store_read(const char *path, uint32_t offset, uint8_t *data, size_t size,
                                    size_t *done)
{
    *done = 0;
    const int file = open(path, O_RDONLY | O_CLOEXEC);
    if (file == -1) {
        return errno == ENOENT ? ALR_FILE_MISSING : ALR_FILE_FAILED;
    }
    ssize_t part = 1;
    while (*done < size && part != 0 && (part > 0 || errno == EINTR)) {
        part = pread(file, data + *done, size - *done, (off_t)offset + (off_t)*done);
        *done += part > 0 ? (size_t)part : 0;
    }
    (void)close(file); /* It was only for reading. */
    return part < 0 ? ALR_FILE_FAILED : ALR_FILE_OK;
}

size_t alr_folder_numbers(const char *path, uint32_t *numbers, size_t limit)
{
    DIR *folder = opendir(path);
    size_t count = 0;
    if (folder == NULL) {
        return 0;
    }
    /* The kernel gives a list with an end. NOLINTNEXTLINE(concurrency-mt-unsafe): one thread. */
    for (struct dirent *item = readdir(folder); item != NULL && count < limit; item = readdir(folder)) {
        if (alr_store_number(item->d_name, &numbers[count])) {
            count++;
        }
    }
    (void)closedir(folder); /* It was only for reading. */
    return count;
}

bool alr_folder_remove(const char *path)
{
    DIR *folder = opendir(path);
    if (folder == NULL) {
        return errno == ENOENT;
    }
    const int descriptor = dirfd(folder);
    /* NOLINTNEXTLINE(concurrency-mt-unsafe): one thread. */
    for (struct dirent *item = readdir(folder); descriptor >= 0 && item != NULL; item = readdir(folder)) {
        /* It fails for "." and "..", and rmdir finds each other failure. */
        (void)unlinkat(descriptor, item->d_name, 0);
    }
    (void)closedir(folder); /* It was only for reading. */
    return rmdir(path) == 0;
}
