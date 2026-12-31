#ifndef ALR_PLATFORM_TREE_H
#define ALR_PLATFORM_TREE_H

/* The folders of the person: a walk through all levels, and new entries with a name from another PC. */

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#include "common/limits.h"
#include "platform/disk.h"

enum alr_tree_kind {
    ALR_TREE_NONE, /* The end of the walk, or no such entry. */
    ALR_TREE_FILE,
    ALR_TREE_FOLDER,
    ALR_TREE_FOLDER_END, /* All entries of the folder were given. */
    ALR_TREE_LINK,       /* A symbolic link or a Windows junction. The walk never follows it. */
    ALR_TREE_SPECIAL     /* A device, a pipe or a socket. */
};

struct alr_tree_level {
    void *handle;  /* The open folder. NULL: it is not open. */
    size_t length; /* The part of <path> that is this folder. */
    uint32_t mode;
};

/* A walk with no recursion. A folder comes before its entries, and its end comes after them. The order of
 * the entries in a folder is the order of the system. */
struct alr_tree {
    enum alr_tree_kind kind; /* The entry at this time. */
    uint32_t mode;           /* Linux: its permission bits. Windows: ALR_DISK_MODE_DEFAULT. */
    size_t name;             /* The position of its name in <path>. For the start of the walk: the end. */
    size_t relative;         /* The position in <path> of the part below the start of the walk. */
    size_t depth;            /* The number of open folders. */
    struct alr_tree_level levels[ALR_MAX_TREE_DEPTH];
    char path[ALR_MAX_FILE_PATH_BYTES];
};

/* The first entry is <path> itself: a file or a folder. A link is followed here, because the person gave
 * the path. Call alr_tree_close after each result. */
enum alr_disk_status alr_tree_open(const char *path, struct alr_tree *tree);
/* Goes to the next entry. An entry that another program deleted in the meantime is left out. */
enum alr_disk_status alr_tree_next(struct alr_tree *tree);
void alr_tree_close(struct alr_tree *tree);

/* The path of an entry directly in <folder>. <name> comes from another PC, so it can be hostile. The result
 * is OK only if <name> is one normal name that this system uses with no change, so never "..", a path, a
 * drive, an alternate stream or a device. An entry that exists must have exactly this name and must not be a
 * link. <kind> is what is there now. */
enum alr_disk_status alr_tree_child(const char *folder, const char *name, char path[ALR_MAX_FILE_PATH_BYTES],
                                    enum alr_tree_kind *kind);

/* Makes a folder and the folders above it. An existing folder is correct too, and it does not change. <made>
 * tells if it is new. A new one has <mode>, but its owner can always write until alr_tree_finish_folder. */
enum alr_disk_status alr_tree_make_folder(const char *path, uint32_t mode, bool *made);
/* Gives a new folder its permissions. Call it after all its entries are there. */
enum alr_disk_status alr_tree_finish_folder(const char *path, uint32_t mode);

#endif
