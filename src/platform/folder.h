#ifndef ALR_PLATFORM_FOLDER_H
#define ALR_PLATFORM_FOLDER_H

/* Folders of the person: read the entries, open files, delete, move. platform/walk.h uses it for a folder with
 * everything in it.
 *
 * All work after alr_folder_open starts at an open folder and uses one name in it, never a path. So a link
 * that another program puts in the place of a folder has no effect: no function here follows a link, except
 * alr_folder_open and the folders above the entry of alr_folder_open_above. */

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#include "common/limits.h"
#include "platform/disk.h"

/* The numbers are also in packets. See common/found.h. */
enum alr_entry_kind {
    ALR_ENTRY_FILE = 1,
    ALR_ENTRY_FOLDER = 2,
    /* A symbolic link, or a junction or a mounted volume of Windows. */
    ALR_ENTRY_LINK = 3,
    /* A device, a pipe or a socket. */
    ALR_ENTRY_SPECIAL = 4
};

struct alr_entry {
    enum alr_entry_kind kind;
    /* Size and time are correct only if this is true. See alr_folder_details. */
    bool detailed;
    uint64_t size;
    int64_t modified; /* Seconds since 1970, UTC. */
    /* UTF-8. A Windows name that is not correct UTF-16 has U+FFFD in it. A Linux name can have each byte. The
     * functions below do not use this text, so they are correct for such a name too. */
    char name[ALR_MAX_FILE_NAME_BYTES];
};

/* Use the functions, not the members. */
struct alr_folder {
    void *handle;
    int descriptor;
    bool open;
    bool started;
    uint64_t volume;
    size_t next; /* The next entry in <data>. */
    size_t used;
    size_t name_size;
    uint16_t name[ALR_MAX_FILE_NAME_CHARS + 1]; /* The current entry, as the system gave it. */
    uint64_t data[ALR_FOLDER_DATA_WORDS];
};

enum alr_folder_use {
    ALR_FOLDER_READ,
    /* The folder is empty at the end and goes away. It stays in its place until then (Windows). */
    ALR_FOLDER_DELETE
};

/* True: names have no difference between upper and lower case, and "\\" separates folders. */
bool alr_folder_windows_names(void);

/* Opens a folder for reading. If <path> is a link, it opens the folder of the link. */
enum alr_disk_status alr_folder_open(const char *path, struct alr_folder *folder);
/* Opens the folder above. The current entry is then the last name of <path>, also if it is a link. A path with
 * no name, for example "/", gives BAD_PATH. */
enum alr_disk_status alr_folder_open_above(const char *path, struct alr_folder *folder, struct alr_entry *entry);
/* Linux: the permission bits of an open folder. Windows: ALR_DISK_MODE_DEFAULT. */
uint32_t alr_folder_mode(const struct alr_folder *folder);
/* A folder that is not open is correct too. */
void alr_folder_close(struct alr_folder *folder);

/* Goes to the next entry. The order comes from the system. <found> is false at the end. */
enum alr_disk_status alr_folder_next(struct alr_folder *folder, struct alr_entry *entry, bool *found);
/* The next entry is the first one again. */
enum alr_disk_status alr_folder_rewind(struct alr_folder *folder);

/* These functions use the current entry. None of them follows a link. */

/* Gets size and time, if the system did not give them with the name. */
enum alr_disk_status alr_folder_details(struct alr_folder *folder, struct alr_entry *entry);
/* CHANGED: it is not a folder now. MOUNT: another disk is there (only for DELETE). SPECIAL: a folder that
 * Linux calculates, for example /proc, inside a normal one (only for READ). */
enum alr_disk_status alr_folder_enter(struct alr_folder *folder, enum alr_folder_use use, struct alr_folder *child);
/* For reading. Close it with alr_disk_close. */
enum alr_disk_status alr_folder_open_file(struct alr_folder *folder, struct alr_disk_file *file);
/* Deletes a file, a link (not its target) or a special file. */
enum alr_disk_status alr_folder_remove(struct alr_folder *folder);
/* Deletes the current entry of <folder>, which is <child>, and closes <child>. If the result is not OK,
 * <child> stays open. */
enum alr_disk_status alr_folder_remove_entered(struct alr_folder *folder, struct alr_folder *child);

/* Gives a file, a folder or a link another path on the same disk. With <replace>, a file can replace another
 * file. Nothing replaces a folder. */
enum alr_disk_status alr_disk_move(const char *from, const char *to, bool replace);

#endif
