#ifndef ALR_PLATFORM_DISK_H
#define ALR_PLATFORM_DISK_H

/* The files of the person, on a Target or on the Controller. The state files of alr are in files.h.
 *
 * Each path is UTF-8. It can have spaces and characters of each language, and it can be longer than the
 * 260 characters of old Windows programs. A relative path starts at the current folder of the process,
 * so the Target Tool accepts only paths for which alr_path_absolute is true. */

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#include "common/limits.h"

enum alr_disk_status {
    ALR_DISK_OK,
    ALR_DISK_MISSING,
    ALR_DISK_DENIED,
    /* Another program uses the file. A later try can work. */
    ALR_DISK_BUSY,
    ALR_DISK_FULL,
    ALR_DISK_FOLDER,
    /* A device, a pipe or a socket. */
    ALR_DISK_SPECIAL,
    ALR_DISK_BAD_PATH,
    /* The new file cannot get the owner or the permissions of the old one. */
    ALR_DISK_RIGHTS,
    /* Another program changed the old file after alr_disk_replace_expect. */
    ALR_DISK_CHANGED,
    ALR_DISK_NOT_FOLDER,
    ALR_DISK_NOT_EMPTY,
    /* More than ALR_MAX_FOLDER_DEPTH folders are in each other. */
    ALR_DISK_DEEP,
    /* Another disk is mounted in the folder. */
    ALR_DISK_MOUNT,
    /* For a move. */
    ALR_DISK_EXISTS,
    ALR_DISK_OTHER_DISK,
    ALR_DISK_INSIDE,
    ALR_DISK_FAILED
};

/* One sentence for a person or an agent. */
const char *alr_disk_text(enum alr_disk_status status);

/* If two values for one path are different, the file changed between them. */
struct alr_disk_stamp {
    uint64_t volume;
    uint64_t file;
    uint64_t size;
    uint64_t time;
    uint64_t change;
};

struct alr_disk_file {
    void *handle;
    int descriptor;
    bool open;
    struct alr_disk_stamp stamp;
};

/* Opens a normal file for reading. Other programs can still use, change and delete it. */
enum alr_disk_status alr_disk_open(const char *path, struct alr_disk_file *file);
/* The standard input of this process. */
enum alr_disk_status alr_disk_open_input(struct alr_disk_file *file);
/* Reads at most <size> bytes. <done> is 0 only at the end of the file. */
enum alr_disk_status alr_disk_read(struct alr_disk_file *file, uint8_t *data, size_t size, size_t *done);
/* A file that is not open is correct too. */
void alr_disk_close(struct alr_disk_file *file);

/* A new version of a file. The data goes to a temporary file in the same folder. The path has the old
 * file until alr_disk_replace_commit puts the full new file there in one step. */
struct alr_disk_replace {
    void *handle;
    int descriptor;
    uint32_t mode; /* Linux: the permissions of the old file. */
    bool open;
    bool exists;   /* There is an old file. */
    bool expected; /* <stamp> is valid. */
    struct alr_disk_stamp stamp;
    char path[ALR_MAX_FILE_PATH_BYTES]; /* Without links. */
    char temporary[ALR_MAX_FILE_PATH_BYTES];
};

/* The new file gets the permissions of the old one. A link stays, and its file is replaced. Missing
 * folders are made. Call alr_disk_replace_stop after each result, also after an error. */
enum alr_disk_status alr_disk_replace_start(const char *path, struct alr_disk_replace *replace);
/* The commit fails if the file is not the same one as at the time of <stamp>. */
void alr_disk_replace_expect(struct alr_disk_replace *replace, const struct alr_disk_stamp *stamp);
/* Takes all bytes or fails. */
enum alr_disk_status alr_disk_replace_write(struct alr_disk_replace *replace, const uint8_t *data, size_t size);
/* After BUSY, the call can be tried again. */
enum alr_disk_status alr_disk_replace_commit(struct alr_disk_replace *replace);
/* Deletes the temporary file, if there is one. It does nothing after a good commit. */
void alr_disk_replace_stop(struct alr_disk_replace *replace);

#endif
