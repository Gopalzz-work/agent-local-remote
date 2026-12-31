#include "platform/walk.h"

#include <assert.h>
#include <string.h>

#include "common/bytes.h"

static void reset(struct alr_walk *walk)
{
    walk->depth = 0;
    walk->above = false;
    walk->given = false;
    walk->leaving = false;
    walk->finished = false;
    walk->status = ALR_DISK_OK;
    walk->use = ALR_FOLDER_READ;
    walk->path[0] = '\0';
    walk->ends[0] = 0;
}

enum alr_disk_status alr_walk_start(struct alr_walk *walk, const char *path)
{
    reset(walk);
    const enum alr_disk_status status = alr_folder_open(path, &walk->levels[0]);
    walk->depth = status == ALR_DISK_OK ? 1 : 0;
    return status;
}

enum alr_disk_status alr_walk_start_at(struct alr_walk *walk, const char *path, enum alr_folder_use use)
{
    reset(walk);
    walk->use = use;
    walk->above = true;
    const enum alr_disk_status status = alr_folder_open_above(path, &walk->levels[0], &walk->entry);
    walk->depth = status == ALR_DISK_OK ? 1 : 0;
    return status;
}

void alr_walk_stop(struct alr_walk *walk)
{
    while (walk->depth > 0) {
        walk->depth--;
        alr_folder_close(&walk->levels[walk->depth]);
    }
}

/* Adds the name of the entry to the path of its folder. */
static bool add_name(struct alr_walk *walk)
{
    const size_t length = strlen(walk->entry.name);
    size_t end = walk->ends[walk->depth - 1];
    if (length + 1 >= sizeof walk->path - end) {
        return false;
    }
    if (end > 0) {
        walk->path[end] = '/';
        end++;
    }
    alr_copy(walk->path + end, walk->entry.name, length + 1);
    return true;
}

static enum alr_walk_event give_entry(struct alr_walk *walk)
{
    if (add_name(walk)) {
        return ALR_WALK_ENTRY;
    }
    walk->status = ALR_DISK_BAD_PATH;
    return ALR_WALK_ERROR;
}

enum alr_walk_event alr_walk_next(struct alr_walk *walk)
{
    if (walk->leaving) {
        assert(walk->depth > 1);
        walk->depth--;
        alr_folder_close(&walk->levels[walk->depth]);
        walk->leaving = false;
        walk->finished = false;
    }
    if (walk->depth == 0) {
        return ALR_WALK_END;
    }
    walk->path[walk->ends[walk->depth - 1]] = '\0';
    if (walk->above && walk->depth == 1) {
        const bool given = walk->given;
        walk->given = true;
        return given ? ALR_WALK_END : give_entry(walk);
    }
    bool found = false;
    if (!walk->finished) {
        const enum alr_disk_status status = alr_folder_next(&walk->levels[walk->depth - 1], &walk->entry, &found);
        if (status != ALR_DISK_OK) {
            walk->status = status;
            walk->finished = true;
            return ALR_WALK_ERROR;
        }
    }
    if (found) {
        return give_entry(walk);
    }
    if (walk->depth == 1) {
        return ALR_WALK_END;
    }
    walk->leaving = true;
    return ALR_WALK_LEAVE;
}

enum alr_disk_status alr_walk_enter(struct alr_walk *walk)
{
    assert(walk->depth > 0 && !walk->leaving);
    if (walk->depth >= ALR_MAX_FOLDER_DEPTH) {
        return ALR_DISK_DEEP;
    }
    const enum alr_disk_status status =
        alr_folder_enter(&walk->levels[walk->depth - 1], walk->use, &walk->levels[walk->depth]);
    if (status == ALR_DISK_OK) {
        walk->ends[walk->depth] = strlen(walk->path);
        walk->depth++;
        walk->finished = false;
    }
    return status;
}

enum alr_disk_status alr_walk_remove(struct alr_walk *walk)
{
    assert(walk->use == ALR_FOLDER_DELETE && walk->depth > 0);
    struct alr_folder *folder = &walk->levels[walk->depth - 1];
    if (!walk->leaving) {
        return alr_folder_remove(folder);
    }
    assert(walk->depth > 1);
    return alr_folder_remove_entered(&walk->levels[walk->depth - 2], folder);
}

enum alr_disk_status alr_walk_again(struct alr_walk *walk)
{
    assert(walk->leaving);
    walk->leaving = false;
    walk->finished = false;
    return alr_folder_rewind(&walk->levels[walk->depth - 1]);
}

struct alr_folder *alr_walk_folder(struct alr_walk *walk)
{
    assert(walk->depth > 0 && !walk->leaving);
    return &walk->levels[walk->depth - 1];
}
