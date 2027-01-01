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
    /* The next three are for a name that comes from another PC. See platform/new_entry.h. */
    ALR_DISK_NAME,
    ALR_DISK_LINK,
    ALR_DISK_OTHER_CASE,
    /* Only after alr_account_refuse_links. */
    ALR_DISK_UNTRUSTED_LINK,
    ALR_DISK_FAILED
};

/* One sentence for a person or an agent. */
const char *alr_disk_text(enum alr_disk_status status);

/* The permissions of a new file or folder: Linux permission bits (0 to 0777), or one of these values. */
#define ALR_DISK_MODE_DEFAULT UINT32_MAX        /* The permissions of the old file, or the normal ones. */
#define ALR_DISK_MODE_EXECUTE (UINT32_MAX - 1U) /* The same, and each reader can also execute the file. */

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
    uint32_t mode; /* Linux: its permission bits. Windows: ALR_DISK_MODE_DEFAULT. */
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
 * file until alr_disk_replace_commit puts the full new file there in one step. If the process ends before the commit, the
 * system deletes the temporary file. Some volumes cannot do this (Linux: NFS and FAT), and the file then stays. */
struct alr_disk_replace {
    void *handle;
    int descriptor;
    int folder;    /* Linux: the folder of the file. It stays the same one if its path changes. */
    uint32_t mode; /* Linux: the permissions of the new file. */
    bool open;
    bool folder_open;
    bool exists;   /* There is an old file. */
    bool set_mode; /* <mode> is valid. */
    bool deletes;  /* Windows: the system deletes the temporary file when its handle closes. */
    /* The caller can set it before the commit: the commit does not wait for the disk. This is much faster for
     * many small files, but after a power failure the file can be empty. */
    bool no_wait;
    bool expected; /* <stamp> is valid. */
    struct alr_disk_stamp stamp;
    char path[ALR_MAX_FILE_PATH_BYTES]; /* Without links. */
    /* Linux: only the name in <folder>. "": there is no file, or it is open and has no name (Linux). */
    char temporary[ALR_MAX_FILE_PATH_BYTES];
};

/* The new file gets the permissions of the old one. A link stays, and its file is replaced. Missing
 * folders are made. Call alr_disk_replace_stop after each result, also after an error. */
enum alr_disk_status alr_disk_replace_start(const char *path, struct alr_disk_replace *replace);
/* The same, but the new file gets <mode>. With permission bits, a read-only old file is replaced too. Windows
 * ignores <mode>. */
enum alr_disk_status alr_disk_replace_start_mode(const char *path, uint32_t mode, struct alr_disk_replace *replace);
/* Puts the data on the disk now. Without it, the commit of a large file stops the process for a long time. */
enum alr_disk_status alr_disk_replace_save(struct alr_disk_replace *replace);
/* The commit fails if the file is not the same one as at the time of <stamp>. */
void alr_disk_replace_expect(struct alr_disk_replace *replace, const struct alr_disk_stamp *stamp);
/* Takes all bytes or fails. */
enum alr_disk_status alr_disk_replace_write(struct alr_disk_replace *replace, const uint8_t *data, size_t size);
/* After BUSY, the call can be tried again. */
enum alr_disk_status alr_disk_replace_commit(struct alr_disk_replace *replace);
/* Deletes the temporary file, if there is one. It does nothing after a good commit. */
void alr_disk_replace_stop(struct alr_disk_replace *replace);

#endif
