#ifndef ALR_PLATFORM_FILES_H
#define ALR_PLATFORM_FILES_H

/* The state files of the programs. Only the user account that made a file can use it. */

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

enum alr_file_status { ALR_FILE_OK, ALR_FILE_MISSING, ALR_FILE_FAILED };

struct alr_lock {
    void *handle;
    int descriptor;
};

/* Joins a folder and a file name. Returns false if <path> is too small. */
bool alr_path_join(const char *folder, const char *name, char *path, size_t size);

bool alr_path_absolute(const char *path);

/* The state folder of an installed Target Tool. On Windows, the system and the administrators can use all
 * files that this process makes after this call. */
bool alr_files_installed(char *path, size_t size);

/* Makes the folder and the folders above it. An existing folder is correct too. */
bool alr_folder_create(const char *path);

/* A file that is larger than <size> gives FAILED. */
enum alr_file_status alr_file_read(const char *path, uint8_t *data, size_t size, size_t *done);
/* Replaces the full file in one step, so that a reader never sees a part of it. */
bool alr_file_write(const char *path, const uint8_t *data, size_t size);
/* A missing file is not an error. */
bool alr_file_remove(const char *path);

/* The lock ends with alr_file_unlock or with the process. */
bool alr_file_lock(const char *path, uint32_t wait_ms, struct alr_lock *lock);
void alr_file_unlock(struct alr_lock *lock);

#endif
