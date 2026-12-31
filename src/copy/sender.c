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

static uint32_t file_mode(const struct alr_sender *sender)
{
    const struct alr_tree *tree = &sender->tree;
    const char *name = tree->path + tree->name;
    if (*name == '\0') { /* The source itself. */
        while (name > tree->path && name[-1] != '/' && name[-1] != '\\') {
            name--;
        }
    }
    for (size_t i = 0; sender->executable != NULL && i < sender->executable->count; i++) {
        if (matches(sender->executable->values[i], name)) {
            return tree->mode == ALR_DISK_MODE_DEFAULT ? ALR_DISK_MODE_EXECUTE : tree->mode | 0111U;
        }
    }
    return tree->mode;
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

/* Announces the entry of the walk. */
static enum alr_copy_state announce(struct alr_sender *sender)
{
    const struct alr_tree *tree = &sender->tree;
    const char *name = tree->path + tree->name;
    const char *relative = tree->path + (tree->name == strlen(tree->path) ? tree->name : tree->relative);
    uint8_t *value = sender->block + ALR_COPY_HEADER_BYTES;
    enum alr_disk_status status = ALR_DISK_OK;
    switch (tree->kind) {
    case ALR_TREE_FILE:
        status = alr_disk_open(tree->path, &sender->file);
        if (status != ALR_DISK_OK) {
            return alr_copy_fail(&sender->report, status, tree->path);
        }
        sender->file_bytes = 0;
        alr_put_u32(value, file_mode(sender));
        put_record(sender, ALR_COPY_FILE, ALR_COPY_MODE_BYTES, name);
        return ALR_COPY_MORE;
    case ALR_TREE_FOLDER:
        sender->report.folders++;
        alr_put_u32(value, tree->mode);
        put_record(sender, ALR_COPY_FOLDER, ALR_COPY_MODE_BYTES, name);
        return ALR_COPY_MORE;
    case ALR_TREE_FOLDER_END:
        put_record(sender, ALR_COPY_FOLDER_END, 0, "");
        return ALR_COPY_MORE;
    case ALR_TREE_LINK:
        alr_copy_skip(&sender->report, ALR_COPY_LINK, relative);
        put_record(sender, ALR_COPY_LINK, 0, relative);
        return ALR_COPY_MORE;
    case ALR_TREE_SPECIAL:
        alr_copy_skip(&sender->report, ALR_COPY_SPECIAL, relative);
        put_record(sender, ALR_COPY_SPECIAL, 0, relative);
        return ALR_COPY_MORE;
    case ALR_TREE_NONE:
    default:
        return ALR_COPY_DONE;
    }
}

bool alr_sender_start(struct alr_sender *sender, const char *path, const struct alr_copy_patterns *executable)
{
    sender->report = (struct alr_copy_report){0};
    sender->executable = executable;
    sender->file = (struct alr_disk_file){.descriptor = -1};
    sender->waiting = 0;
    const enum alr_disk_status status = alr_tree_open(path, &sender->tree);
    if (status != ALR_DISK_OK) {
        (void)alr_copy_fail(&sender->report, status, path); /* The result says it. */
        return false;
    }
    return announce(sender) == ALR_COPY_MORE;
}

static enum alr_copy_state read_file(struct alr_sender *sender)
{
    size_t done = 0;
    const enum alr_disk_status status =
        alr_disk_read(&sender->file, sender->block, sizeof sender->block, &done);
    if (status != ALR_DISK_OK) {
        return alr_copy_fail(&sender->report, status, sender->tree.path);
    }
    if (done > 0) {
        sender->file_bytes += done;
        sender->channel = ALR_COPY_CONTENT;
        sender->waiting = done;
        return ALR_COPY_MORE;
    }
    alr_disk_close(&sender->file);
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
    const enum alr_disk_status status = alr_tree_next(&sender->tree);
    return status == ALR_DISK_OK ? announce(sender) : alr_copy_fail(&sender->report, status, sender->tree.path);
}

void alr_sender_stop(struct alr_sender *sender)
{
    alr_disk_close(&sender->file);
    alr_tree_close(&sender->tree);
}
