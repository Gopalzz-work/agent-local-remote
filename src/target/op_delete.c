#include <inttypes.h>
#include <stdio.h>

#include "common/bytes.h"
#include "target/operations_list.h"
#include "target/visit.h"

/* DELETE and MOVE. See common/found.h.
 *
 * A delete never follows a link: platform/folder.h opens each folder from the open folder above it. It
 * continues after an entry that is not possible, and the result has the number of these entries. */

/* ENTRIES: in one turn, so that the other requests also get turns. TRIES: another program can make new files in a
 * folder that alr just made empty. */
enum { ENTRIES = 16, TRIES = 3 };

struct deletion {
    struct alr_visit *visit; /* NULL: the request waits for one. */
    bool with_folders;
    /* The folder of this level has an entry that stays, so the folder stays too. */
    bool stays[ALR_MAX_FOLDER_DEPTH + 1];
    uint8_t tries[ALR_MAX_FOLDER_DEPTH + 1];
    char path[ALR_MAX_FILE_PATH_BYTES];
};

static struct deletion deletions[ALR_MAX_REQUESTS];

bool alr_delete_start(struct alr_request *request, const uint8_t *arguments, size_t size)
{
    struct deletion *deletion = &deletions[request->slot];
    deletion->visit = NULL;
    if (size < 1 || (arguments[0] & ~(uint32_t)ALR_DELETE_FOLDER) != 0) {
        return false;
    }
    deletion->with_folders = arguments[0] != 0;
    return alr_request_path(request, arguments + 1, size - 1, deletion->path);
}

static void count(struct deletion *deletion, enum alr_disk_status status)
{
    struct alr_visit *visit = deletion->visit;
    if (status == ALR_DISK_OK) {
        visit->found += visit->found < UINT32_MAX ? 1 : 0;
        return;
    }
    if (status == ALR_DISK_MISSING) {
        return; /* Another program deleted it. */
    }
    alr_visit_failed(visit, visit->walk.path, status);
    for (size_t i = 0; i <= visit->walk.depth && i <= ALR_MAX_FOLDER_DEPTH; i++) {
        deletion->stays[i] = true;
    }
}

static void delete_entry(struct deletion *deletion)
{
    struct alr_walk *walk = &deletion->visit->walk;
    enum alr_disk_status status = ALR_DISK_CHANGED;
    if (walk->entry.kind == ALR_ENTRY_FOLDER) {
        status = alr_walk_enter(walk);
        if (status == ALR_DISK_OK) {
            deletion->stays[walk->depth] = false;
            deletion->tries[walk->depth] = 0;
            return;
        }
    }
    /* CHANGED: a link or a file is now in the place of the folder. */
    count(deletion, status == ALR_DISK_CHANGED ? alr_walk_remove(walk) : status);
}

static void leave_folder(struct deletion *deletion)
{
    struct alr_walk *walk = &deletion->visit->walk;
    if (deletion->stays[walk->depth]) {
        return;
    }
    enum alr_disk_status status = alr_walk_remove(walk);
    if (status == ALR_DISK_NOT_EMPTY && deletion->tries[walk->depth] < TRIES) {
        deletion->tries[walk->depth]++;
        status = alr_walk_again(walk);
        if (status == ALR_DISK_OK) {
            return;
        }
    }
    count(deletion, status);
}

static void finish(struct alr_request *request, const struct alr_visit *visit)
{
    char text[ALR_MAX_RESULT_TEXT_BYTES] = "";
    if (visit->failed > 0) {
        /* The last part is cut if it is too long. */
        const int length = snprintf(text, sizeof text,
                                    "%" PRIu32 " files or folders were not deleted, and %" PRIu32 " were. The first one: ",
                                    visit->failed, visit->found);
        if (length > 0 && (size_t)length < sizeof text) {
            (void)snprintf(text + length, sizeof text - (size_t)length, "%s", visit->first_failure);
        }
    }
    alr_request_finish(request, visit->failed > 0 ? ALR_STATUS_FAILED : ALR_STATUS_OK, visit->found, text);
}

/* Finds the entry. A folder needs the option. */
static bool open_path(struct alr_request *request, struct deletion *deletion)
{
    struct alr_walk *walk = &deletion->visit->walk;
    const enum alr_disk_status status = alr_walk_start_at(walk, deletion->path, ALR_FOLDER_DELETE);
    if (status != ALR_DISK_OK) {
        alr_request_finish(request, ALR_STATUS_FAILED, 0, alr_disk_text(status));
        return false;
    }
    if (walk->entry.kind == ALR_ENTRY_FOLDER && !deletion->with_folders) {
        alr_request_finish(request, ALR_STATUS_FAILED, 0,
                           "The path is a folder. The option --folder deletes it with everything in it.");
        return false;
    }
    return true;
}

bool alr_delete_step(struct alr_request *request)
{
    struct deletion *deletion = &deletions[request->slot];
    if (deletion->visit == NULL) {
        deletion->visit = alr_visit_get(request);
        if (deletion->visit == NULL) {
            return false;
        }
        if (!open_path(request, deletion)) {
            return true;
        }
    }
    struct alr_visit *visit = deletion->visit;
    for (int i = 0; i < ENTRIES; i++) {
        const enum alr_walk_event event = alr_walk_next(&visit->walk);
        if (event == ALR_WALK_END) {
            finish(request, visit);
            return true;
        }
        if (event == ALR_WALK_ENTRY) {
            delete_entry(deletion);
        } else if (event == ALR_WALK_LEAVE) {
            leave_folder(deletion);
        } else {
            count(deletion, visit->walk.status);
        }
    }
    return true;
}

void alr_delete_stop(struct alr_request *request)
{
    struct deletion *deletion = &deletions[request->slot];
    alr_visit_free(deletion->visit);
    deletion->visit = NULL;
}

bool alr_move_start(struct alr_request *request, const uint8_t *arguments, size_t size)
{
    enum { HEADER_BYTES = 3 };
    char from[ALR_MAX_FILE_PATH_BYTES];
    char to[ALR_MAX_FILE_PATH_BYTES];
    if (size < HEADER_BYTES || (arguments[0] & ~(uint32_t)ALR_MOVE_REPLACE) != 0) {
        return false;
    }
    const size_t length = alr_get_u16(arguments + 1);
    if (length > size - HEADER_BYTES || !alr_request_path(request, arguments + HEADER_BYTES, length, from) ||
        !alr_request_path(request, arguments + HEADER_BYTES + length, size - HEADER_BYTES - length, to)) {
        return false;
    }
    const enum alr_disk_status status = alr_disk_move(from, to, arguments[0] != 0);
    alr_request_finish(request, status == ALR_DISK_OK ? ALR_STATUS_OK : ALR_STATUS_FAILED, 0, alr_disk_text(status));
    return true;
}
