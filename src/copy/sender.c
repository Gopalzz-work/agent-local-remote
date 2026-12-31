#include <assert.h>
#include <string.h>

#include "common/bytes.h"
#include "copy/copy.h"

_Static_assert(ALR_COPY_RECORD_BYTES <= ALR_BLOCK_BYTES, "a record must fit in one packet");

static bool matches(const char *pattern, const char *name)
{
    const char *star = NULL;
    const char *again = name;
    while (*name != '\0') {
        if (*pattern == '*') {
            star = pattern;
            pattern++;
            again = name;
        } else if (*pattern == '?' || *pattern == *name) {
            pattern++;
            name++;
        } else if (star != NULL) {
            /* The star takes one more character. */
            pattern = star + 1;
            again++;
            name = again;
        } else {
            return false;
        }
    }
    while (*pattern == '*') {
        pattern++;
    }
    return *pattern == '\0';
}

static uint32_t file_mode(const struct alr_sender *sender, const char *name)
{
    enum { EXECUTE_BITS = 0111 };
    const uint32_t mode = sender->file.mode;
    for (size_t i = 0; sender->executable != NULL && i < sender->executable->count; i++) {
        if (matches(sender->executable->values[i], name)) {
            return mode == ALR_DISK_MODE_DEFAULT ? ALR_DISK_MODE_EXECUTE : mode | (uint32_t)EXECUTE_BITS;
        }
    }
    return mode;
}

/* Puts a record in the block. The value is <size> bytes that are already behind the header, then <text>. */
static void put_record(struct alr_sender *sender, enum alr_copy_kind kind, size_t size, const char *text)
{
    const size_t length = strlen(text);
    assert(sender->waiting == 0 && size + length <= sizeof sender->block - ALR_COPY_HEADER_BYTES);
    sender->block[0] = (uint8_t)kind;
    alr_put_u16(sender->block + 1, (uint16_t)(size + length));
    alr_copy(sender->block + ALR_COPY_HEADER_BYTES + size, text, length);
    sender->channel = ALR_COPY_ENTRY;
    sender->waiting = ALR_COPY_HEADER_BYTES + size + length;
}

static void put_named(struct alr_sender *sender, enum alr_copy_kind kind, uint32_t mode, const char *name)
{
    alr_put_u32(sender->block + ALR_COPY_HEADER_BYTES, mode);
    put_record(sender, kind, ALR_COPY_MODE_BYTES, name);
}

static void put_skipped(struct alr_sender *sender, enum alr_copy_kind kind)
{
    alr_copy_skip(&sender->report, kind, sender->walk.path);
    put_record(sender, kind, 0, sender->walk.path);
}

static void put_folder(struct alr_sender *sender, const char *name)
{
    sender->report.folders++;
    put_named(sender, ALR_COPY_FOLDER, alr_folder_mode(alr_walk_folder(&sender->walk)), name);
}

/* The last name of the source. */
static const char *own_name(const char *path)
{
    const char *name = path + strlen(path);
    while (name > path && name[-1] != '/' && (name[-1] != '\\' || !alr_folder_windows_names())) {
        name--;
    }
    return name;
}

bool alr_sender_start(struct alr_sender *sender, const char *path, const struct alr_copy_patterns *executable)
{
    const size_t length = strlen(path);
    sender->report = (struct alr_copy_report){0};
    sender->executable = executable;
    sender->file = (struct alr_disk_file){.descriptor = -1};
    sender->file_bytes = 0;
    sender->waiting = 0;
    sender->walk.depth = 0;
    sender->folder = false;
    sender->finished = false;
    enum alr_disk_status status = ALR_DISK_BAD_PATH;
    if (length < sizeof sender->path) {
        alr_copy(sender->path, path, length + 1);
        status = alr_disk_open(path, &sender->file);
    }
    if (status == ALR_DISK_OK) {
        put_named(sender, ALR_COPY_FILE, file_mode(sender, own_name(path)), "");
        return true;
    }
    if (status == ALR_DISK_FOLDER) {
        sender->folder = true;
        status = alr_walk_start(&sender->walk, path);
    }
    if (status == ALR_DISK_OK) {
        put_folder(sender, "");
        return true;
    }
    (void)alr_copy_fail(&sender->report, status, path, ""); /* The result says it. */
    return false;
}

/* Announces the entry of the walk. An entry that another program deleted after the walk found it is left out. */
static enum alr_copy_state announce(struct alr_sender *sender)
{
    struct alr_walk *walk = &sender->walk;
    enum alr_disk_status status = ALR_DISK_OK;
    switch (walk->entry.kind) {
    case ALR_ENTRY_FILE:
        status = alr_folder_open_file(alr_walk_folder(walk), &sender->file);
        if (status == ALR_DISK_OK) {
            sender->file_bytes = 0;
            put_named(sender, ALR_COPY_FILE, file_mode(sender, walk->entry.name), walk->entry.name);
        }
        break;
    case ALR_ENTRY_FOLDER:
        status = alr_walk_enter(walk);
        if (status == ALR_DISK_OK) {
            put_folder(sender, walk->entry.name);
        } else if (status == ALR_DISK_SPECIAL) { /* For example /proc. */
            put_skipped(sender, ALR_COPY_SPECIAL);
            status = ALR_DISK_OK;
        }
        break;
    case ALR_ENTRY_LINK:
        put_skipped(sender, ALR_COPY_LINK);
        break;
    case ALR_ENTRY_SPECIAL:
    default:
        put_skipped(sender, ALR_COPY_SPECIAL);
        break;
    }
    return status == ALR_DISK_OK || status == ALR_DISK_MISSING
               ? ALR_COPY_MORE
               : alr_copy_fail(&sender->report, status, sender->path, walk->path);
}

static enum alr_copy_state next_entry(struct alr_sender *sender)
{
    switch (alr_walk_next(&sender->walk)) {
    case ALR_WALK_ENTRY:
        return announce(sender);
    case ALR_WALK_LEAVE:
        put_record(sender, ALR_COPY_FOLDER_END, 0, "");
        return ALR_COPY_MORE;
    case ALR_WALK_END:
        sender->finished = true;
        put_record(sender, ALR_COPY_FOLDER_END, 0, "");
        return ALR_COPY_MORE;
    case ALR_WALK_ERROR:
    default:
        return alr_copy_fail(&sender->report, sender->walk.status, sender->path, sender->walk.path);
    }
}

static enum alr_copy_state read_file(struct alr_sender *sender)
{
    size_t done = 0;
    const enum alr_disk_status status =
        alr_disk_read(&sender->file, sender->block, sizeof sender->block, &done);
    if (status != ALR_DISK_OK) {
        return alr_copy_fail(&sender->report, status, sender->path, sender->folder ? sender->walk.path : "");
    }
    if (done > 0) {
        sender->file_bytes += done;
        sender->channel = ALR_COPY_CONTENT;
        sender->waiting = done;
        return ALR_COPY_MORE;
    }
    alr_disk_close(&sender->file);
    sender->finished = !sender->folder;
    sender->report.files++;
    sender->report.bytes += sender->file_bytes;
    alr_put_u32(sender->block + ALR_COPY_HEADER_BYTES, (uint32_t)(sender->file_bytes >> 32U));
    alr_put_u32(sender->block + ALR_COPY_HEADER_BYTES + 4, (uint32_t)(sender->file_bytes & UINT32_MAX));
    put_record(sender, ALR_COPY_FILE_END, sizeof(uint64_t), "");
    return ALR_COPY_MORE;
}

enum alr_copy_state alr_sender_step(struct alr_sender *sender, struct alr_stream *stream, bool *moved)
{
    *moved = true;
    if (sender->waiting > 0) {
        /* The stream takes the full block or nothing. */
        *moved = alr_stream_send(stream, sender->channel, sender->block, sender->waiting) > 0;
        sender->waiting = *moved ? 0 : sender->waiting;
        return ALR_COPY_MORE;
    }
    if (sender->file.open) {
        return read_file(sender);
    }
    return sender->finished ? ALR_COPY_DONE : next_entry(sender);
}

void alr_sender_stop(struct alr_sender *sender)
{
    alr_disk_close(&sender->file);
    alr_walk_stop(&sender->walk);
}
