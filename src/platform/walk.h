#ifndef ALR_PLATFORM_WALK_H
#define ALR_PLATFORM_WALK_H

/* Visits everything in a folder, with no recursion. It never follows a link, so it cannot leave the folder and
 * cannot go in a circle. The depth has a limit.
 *
 *     status = alr_walk_start(&walk, path);
 *     while ((event = alr_walk_next(&walk)) != ALR_WALK_END) {
 *         ENTRY: walk.entry and walk.path. For a folder, call alr_walk_enter to see its content.
 *         LEAVE: all entries of the folder walk.path were visited.
 *         ERROR: walk.status is the reason, and walk.path is the folder. The walk continues.
 *     }
 *     alr_walk_stop(&walk);
 *
 * A caller with an event loop can do a few steps in each turn. */

#include "platform/folder.h"

enum alr_walk_event { ALR_WALK_ENTRY, ALR_WALK_LEAVE, ALR_WALK_ERROR, ALR_WALK_END };

/* About 300 KB. Keep it in a fixed array. */
struct alr_walk {
    struct alr_entry entry;
    enum alr_disk_status status;
    /* From the start folder, with "/" between the names on each system. "" is the start folder. */
    char path[ALR_MAX_FILE_PATH_BYTES];

    /* The number of open levels. It counts the start, and after LEAVE also the folder of the event. */
    size_t depth;

    /* Only for walk.c. */
    enum alr_folder_use use;
    bool above;    /* The first level is the folder above the start. */
    bool given;    /* Its only entry was visited. */
    bool leaving;
    bool finished; /* The current level has no more entries. */
    size_t ends[ALR_MAX_FOLDER_DEPTH]; /* The size of the path of each level. */
    struct alr_folder levels[ALR_MAX_FOLDER_DEPTH];
};

/* Visits the content of a folder for reading. */
enum alr_disk_status alr_walk_start(struct alr_walk *walk, const char *path);
/* The first entry is <path> itself, and there is no other one beside it. A link at <path> is an entry with the
 * kind LINK. walk.path starts with the last name of <path>. */
enum alr_disk_status alr_walk_start_at(struct alr_walk *walk, const char *path, enum alr_folder_use use);
/* Call it after each start, also after an error. */
void alr_walk_stop(struct alr_walk *walk);

enum alr_walk_event alr_walk_next(struct alr_walk *walk);

/* After ENTRY. The next events are for the content of this folder, and then LEAVE follows. If the result is
 * not OK, the walk continues after the folder. */
enum alr_disk_status alr_walk_enter(struct alr_walk *walk);
/* After ENTRY: deletes the entry, which is not a folder. After LEAVE: deletes the folder. */
enum alr_disk_status alr_walk_remove(struct alr_walk *walk);
/* After LEAVE: visits the content of the folder one more time. */
enum alr_disk_status alr_walk_again(struct alr_walk *walk);
/* After ENTRY: the folder with the current entry. */
struct alr_folder *alr_walk_folder(struct alr_walk *walk);

#endif
