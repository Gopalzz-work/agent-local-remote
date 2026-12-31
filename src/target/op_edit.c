#include <assert.h>
#include <inttypes.h>
#include <stdio.h>
#include <string.h>

#include "common/bytes.h"
#include "platform/disk.h"
#include "platform/memory.h"
#include "target/operations_list.h"
#include "target/replace.h"
#include "target/version.h"

/* Replaces exact text in a file. The old file stays until the new one is complete.
 * Arguments: flags (1 byte, 1 = replace each occurrence), size of the version (1 byte), version, path.
 * Data: the old text on channel 1, then the new text on channel 2, then END.
 * Result: the text is the version of the new file, and the code is the number of replacements. */

enum { FIXED_BYTES = 2, FLAG_ALL = 1, OLD_CHANNEL = 1, NEW_CHANNEL = 2, MESSAGE_BYTES = 200 };

enum phase { RECEIVE, WAIT, LOAD, REPLACE, SAVE, COMMIT };

struct editing {
    enum phase phase;
    bool all;
    char version[ALR_FILE_VERSION_CHARS + 1]; /* The one that the agent read. */
    char path[ALR_MAX_FILE_PATH_BYTES];
    size_t old_size;
    size_t new_size;
    uint8_t text[ALR_MAX_EDIT_TEXT_BYTES]; /* The old text, then the new text. */
};

static struct editing *edits; /* ALR_MAX_REQUESTS entries. */

/* The memory for a full file. Only one edit at a time uses it, and it never waits for the network then. */
struct work {
    const struct alr_request *owner;
    struct alr_disk_file file;
    struct alr_disk_replace replace;
    struct alr_version version;
    struct alr_replace search;
    size_t size;
    size_t saved;
    uint64_t commit_end;
    uint8_t old_file[ALR_MAX_EDIT_FILE_BYTES + 1U]; /* One more byte finds a file that is too large. */
    uint8_t new_file[ALR_MAX_EDIT_FILE_BYTES];
    uint16_t symbols[ALR_MAX_EDIT_TEXT_BYTES];
    uint32_t next[ALR_MAX_EDIT_TEXT_BYTES];
};

static struct work *work;

bool alr_edit_open(void)
{
    edits = alr_start_memory(ALR_MAX_REQUESTS, sizeof *edits);
    work = alr_start_memory(1, sizeof *work);
    return edits != NULL && work != NULL;
}

static void fail(struct alr_request *request, const char *text)
{
    alr_request_finish(request, ALR_STATUS_FAILED, 0, text);
}

bool alr_edit_start(struct alr_request *request, const uint8_t *arguments, size_t size)
{
    struct editing *edit = &edits[request->slot];
    if (size < FIXED_BYTES || arguments[0] > FLAG_ALL) {
        return false;
    }
    const size_t version = arguments[1];
    if (version > size - FIXED_BYTES) {
        return false;
    }
    if (version != 0 && version != ALR_FILE_VERSION_CHARS) {
        alr_request_finish(request, ALR_STATUS_BAD_REQUEST, 0, "The version of the file is not correct.");
        return false;
    }
    if (!alr_request_path(request, arguments + FIXED_BYTES + version, size - FIXED_BYTES - version, edit->path)) {
        return false;
    }
    alr_copy(edit->version, arguments + FIXED_BYTES, version);
    edit->version[version] = '\0';
    edit->all = arguments[0] == FLAG_ALL;
    edit->old_size = 0;
    edit->new_size = 0;
    edit->phase = RECEIVE;
    return true;
}

static bool receive(struct alr_request *request, struct editing *edit)
{
    struct alr_chunk chunk;
    if (!alr_stream_peek(request->stream, &chunk)) {
        if (!alr_stream_ended(request->stream)) {
            return false;
        }
        edit->phase = WAIT;
        if (edit->old_size == 0) {
            fail(request, "The old text is empty.");
        }
        return true;
    }
    const size_t used = edit->old_size + edit->new_size;
    if (chunk.size > sizeof edit->text - used) {
        fail(request, "The old text and the new text are together larger than 128 KB.");
    } else if (chunk.channel == NEW_CHANNEL) {
        edit->new_size += chunk.size;
    } else if (chunk.channel == OLD_CHANNEL && edit->new_size == 0) {
        edit->old_size += chunk.size;
    } else {
        alr_request_finish(request, ALR_STATUS_BAD_REQUEST, 0, "The data of the request is wrong.");
    }
    if (!request->finished) {
        alr_copy(edit->text + used, chunk.data, chunk.size);
    }
    alr_stream_consume(request->stream, chunk.size);
    return true;
}

static void open_file(struct alr_request *request, struct editing *edit)
{
    work->owner = request;
    work->size = 0;
    work->saved = 0;
    work->commit_end = 0;
    const enum alr_disk_status status = alr_disk_open(edit->path, &work->file);
    if (status != ALR_DISK_OK) {
        fail(request, alr_disk_text(status));
    } else if (!alr_version_start(&work->version)) {
        fail(request, alr_disk_text(ALR_DISK_FAILED));
    }
    edit->phase = LOAD;
}

/* The full file is in the memory. */
static void check_file(struct alr_request *request, struct editing *edit)
{
    char version[ALR_FILE_VERSION_CHARS + 1];
    if (edit->version[0] == '\0') {
        fail(request, "An edit needs the version of the file. Read the file to get it.");
        return;
    }
    if (!alr_version_text(&work->version, version)) {
        fail(request, alr_disk_text(ALR_DISK_FAILED));
        return;
    }
    if (strcmp(version, edit->version) != 0) {
        fail(request, alr_disk_text(ALR_DISK_CHANGED));
        return;
    }
    work->search = (struct alr_replace){.file = work->old_file,
                                       .file_size = work->size,
                                       .output = work->new_file,
                                       .output_space = sizeof work->new_file,
                                       .symbols = work->symbols,
                                       .next = work->next,
                                       .all = edit->all};
    const enum alr_replace_status status =
        alr_replace_start(&work->search, edit->text, edit->old_size, edit->text + edit->old_size, edit->new_size);
    if (status == ALR_REPLACE_SAME) {
        fail(request, "The old text and the new text are the same.");
    } else if (status == ALR_REPLACE_ENCODING) {
        fail(request, "The text has characters that do not fit the encoding of the file.");
    }
    edit->phase = REPLACE;
}

static void load(struct alr_request *request, struct editing *edit)
{
    size_t done = 0;
    size_t space = sizeof work->old_file - work->size;
    space = space < ALR_BLOCK_BYTES ? space : ALR_BLOCK_BYTES;
    uint8_t *block = work->old_file + work->size;
    const enum alr_disk_status status = alr_disk_read(&work->file, block, space, &done);
    work->size += done;
    if (status != ALR_DISK_OK) {
        fail(request, alr_disk_text(status));
    } else if (work->size > ALR_MAX_EDIT_FILE_BYTES || work->file.stamp.size > ALR_MAX_EDIT_FILE_BYTES) {
        fail(request, "The file is larger than 16 MB, so alr cannot edit it.");
    } else if (done == 0) {
        check_file(request, edit);
    } else if (!alr_version_add(&work->version, block, done)) {
        fail(request, alr_disk_text(ALR_DISK_FAILED));
    }
}

/* Starts the new file after a good search. */
static void create_file(struct alr_request *request, struct editing *edit)
{
    const struct alr_disk_stamp stamp = work->file.stamp;
    alr_disk_close(&work->file);
    alr_version_stop(&work->version);
    const enum alr_disk_status status = alr_disk_replace_start(edit->path, &work->replace);
    if (status != ALR_DISK_OK) {
        fail(request, alr_disk_text(status));
        return;
    }
    alr_disk_replace_expect(&work->replace, &stamp);
    if (!alr_version_start(&work->version)) {
        fail(request, alr_disk_text(ALR_DISK_FAILED));
    }
    edit->phase = SAVE;
}

static void search(struct alr_request *request, struct editing *edit)
{
    char text[MESSAGE_BYTES];
    const enum alr_replace_status status = alr_replace_step(&work->search);
    const uint32_t count = work->search.count;
    if (status == ALR_REPLACE_MORE) {
        return;
    }
    if (status == ALR_REPLACE_LARGE) {
        fail(request, "The new file would be larger than 16 MB.");
    } else if (count == 0) {
        fail(request, "The old text is not in the file.");
    } else if (count > 1 && !edit->all) {
        /* The buffer is larger than each possible text. */
        (void)snprintf(text, sizeof text,
                       "The old text is in the file %" PRIu32 " times. Add more text around it, or replace all.",
                       count);
        fail(request, text);
    } else {
        create_file(request, edit);
    }
}

static void save(struct alr_request *request, struct editing *edit)
{
    const size_t left = work->search.output_size - work->saved;
    const size_t size = left < ALR_BLOCK_BYTES ? left : ALR_BLOCK_BYTES;
    const uint8_t *block = work->new_file + work->saved;
    if (size == 0) {
        edit->phase = COMMIT;
        return;
    }
    const enum alr_disk_status status = alr_disk_replace_write(&work->replace, block, size);
    if (status != ALR_DISK_OK || !alr_version_add(&work->version, block, size)) {
        fail(request, alr_disk_text(status == ALR_DISK_OK ? ALR_DISK_FAILED : status));
    }
    work->saved += size;
}

bool alr_edit_step(struct alr_request *request)
{
    struct editing *edit = &edits[request->slot];
    assert(edit->phase <= WAIT || work->owner == request);
    switch (edit->phase) {
    case RECEIVE:
        return receive(request, edit);
    case WAIT:
        if (work->owner != NULL) {
            return false;
        }
        open_file(request, edit);
        return true;
    case LOAD:
        load(request, edit);
        return true;
    case REPLACE:
        search(request, edit);
        return true;
    case SAVE:
        save(request, edit);
        return true;
    case COMMIT:
    default:
        return alr_replace_finish(request, &work->replace, &work->version, work->search.count, &work->commit_end);
    }
}

void alr_edit_stop(struct alr_request *request)
{
    if (work->owner == request) {
        alr_disk_close(&work->file);
        alr_disk_replace_stop(&work->replace);
        alr_version_stop(&work->version);
        work->owner = NULL;
    }
}
