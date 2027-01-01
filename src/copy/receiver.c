#include <assert.h>
#include <string.h>

#include "common/bytes.h"
#include "copy/copy.h"
#include "platform/new_entry.h"
#include "platform/platform.h"

static const char wrong_data[] = "The data of the copy is not correct.";

void alr_receiver_start(struct alr_receiver *receiver, const char *path)
{
    const size_t length = strlen(path);
    assert(length > 0 && length < sizeof receiver->path);
    receiver->report = (struct alr_copy_report){0};
    receiver->replace.open = false;
    receiver->replace.folder_open = false;
    receiver->replace.temporary[0] = '\0';
    receiver->file_bytes = 0;
    receiver->commit_end = 0;
    receiver->unsaved = 0;
    receiver->depth = 0;
    receiver->used = 0;
    receiver->started = false;
    receiver->file_open = false;
    receiver->done = false;
    alr_copy(receiver->path, path, length + 1);
}

static enum alr_copy_state fail(struct alr_receiver *receiver, enum alr_disk_status status)
{
    return alr_copy_fail(&receiver->report, status, receiver->path, "");
}

/* The source or an entry of it is complete. The path is the folder above again. */
static enum alr_copy_state close_entry(struct alr_receiver *receiver)
{
    if (receiver->depth == 0) {
        receiver->done = true;
        return ALR_COPY_DONE;
    }
    receiver->path[receiver->levels[receiver->depth - 1].length] = '\0';
    return ALR_COPY_MORE;
}

/* Finds the place of a new entry and puts it in <path>. */
static enum alr_copy_state open_entry(struct alr_receiver *receiver, const char *name, bool folder)
{
    char path[ALR_MAX_FILE_PATH_BYTES];
    enum alr_entry_kind kind = ALR_ENTRY_FILE;
    bool exists = false;
    if (!receiver->started) {
        /* The person gave the path of the source, so its name is not used. */
        receiver->started = true;
        return name[0] == '\0' ? ALR_COPY_MORE : alr_copy_fail_text(&receiver->report, wrong_data);
    }
    if (receiver->depth == 0) {
        return alr_copy_fail_text(&receiver->report, wrong_data);
    }
    enum alr_disk_status status = alr_new_entry(receiver->path, name, path, &exists, &kind);
    if (status == ALR_DISK_OK && exists && (kind == ALR_ENTRY_FOLDER) != folder) {
        status = folder ? ALR_DISK_NOT_FOLDER : ALR_DISK_FOLDER;
    }
    if (status == ALR_DISK_NAME) {
        return alr_copy_fail(&receiver->report, status, receiver->path, name);
    }
    if (status == ALR_DISK_BAD_PATH) {
        return fail(receiver, status);
    }
    alr_copy(receiver->path, path, strlen(path) + 1);
    return status == ALR_DISK_OK ? ALR_COPY_MORE : fail(receiver, status);
}

static enum alr_copy_state open_folder(struct alr_receiver *receiver, uint32_t mode, const char *name)
{
    bool made = false;
    const enum alr_copy_state state = open_entry(receiver, name, true);
    if (state != ALR_COPY_MORE) {
        return state;
    }
    if (receiver->depth == ALR_MAX_FOLDER_DEPTH) {
        return fail(receiver, ALR_DISK_DEEP);
    }
    const enum alr_disk_status status = alr_new_folder(receiver->path, mode, &made);
    if (status != ALR_DISK_OK) {
        return fail(receiver, status);
    }
    receiver->levels[receiver->depth] =
        (struct alr_receiver_level){.length = strlen(receiver->path), .mode = mode, .made = made};
    receiver->depth++;
    receiver->report.folders++;
    return ALR_COPY_MORE;
}

static enum alr_copy_state close_folder(struct alr_receiver *receiver)
{
    if (receiver->depth == 0) {
        return alr_copy_fail_text(&receiver->report, wrong_data);
    }
    receiver->depth--;
    const struct alr_receiver_level *level = &receiver->levels[receiver->depth];
    const enum alr_disk_status status =
        level->made ? alr_new_folder_finish(receiver->path, level->mode) : ALR_DISK_OK;
    return status == ALR_DISK_OK ? close_entry(receiver) : fail(receiver, status);
}

static enum alr_copy_state open_file(struct alr_receiver *receiver, uint32_t mode, const char *name)
{
    const enum alr_copy_state state = open_entry(receiver, name, false);
    if (state != ALR_COPY_MORE) {
        return state;
    }
    receiver->file_bytes = 0;
    receiver->unsaved = 0;
    receiver->commit_end = 0;
    receiver->file_open = true;
    const enum alr_disk_status status = alr_disk_replace_start_mode(receiver->path, mode, &receiver->replace);
    return status == ALR_DISK_OK ? ALR_COPY_MORE : fail(receiver, status);
}

/* Gives the complete file its name. Another program can use the old file for a short time. */
static enum alr_copy_state commit(struct alr_receiver *receiver, bool *moved)
{
    const enum alr_disk_status status = alr_disk_replace_commit(&receiver->replace);
    if (status == ALR_DISK_BUSY && alr_platform_now_ms() < receiver->commit_end) {
        *moved = false;
        return ALR_COPY_MORE;
    }
    if (status != ALR_DISK_OK) {
        return fail(receiver, status);
    }
    receiver->commit_end = 0;
    receiver->file_open = false;
    receiver->report.files++;
    receiver->report.bytes += receiver->file_bytes;
    return close_entry(receiver);
}

static enum alr_copy_state on_record(struct alr_receiver *receiver, bool *moved)
{
    const uint8_t *value = receiver->record + ALR_COPY_HEADER_BYTES;
    const size_t size = receiver->used - ALR_COPY_HEADER_BYTES;
    const uint8_t kind = receiver->record[0];
    receiver->record[receiver->used] = '\0';
    receiver->used = 0;
    if (kind == ALR_COPY_FILE_END) {
        if (!receiver->file_open || size != sizeof(uint64_t) ||
            (((uint64_t)alr_get_u32(value) << 32U) | alr_get_u32(value + 4)) != receiver->file_bytes) {
            return alr_copy_fail_text(&receiver->report, wrong_data);
        }
        receiver->commit_end = alr_platform_now_ms() + ALR_REPLACE_MS;
        /* A folder can have many thousand small files, and one wait for the disk can need 10 ms. */
        receiver->replace.no_wait = receiver->depth > 0 && receiver->file_bytes < ALR_COPY_SAVE_BYTES;
        return commit(receiver, moved);
    }
    const bool has_mode = kind == ALR_COPY_FILE || kind == ALR_COPY_FOLDER;
    const size_t fixed = has_mode ? ALR_COPY_MODE_BYTES : 0;
    if (receiver->file_open || size < fixed || memchr(value + fixed, '\0', size - fixed) != NULL) {
        return alr_copy_fail_text(&receiver->report, wrong_data);
    }
    const char *text = (const char *)value + fixed;
    switch (kind) {
    case ALR_COPY_FILE:
        return open_file(receiver, alr_get_u32(value), text);
    case ALR_COPY_FOLDER:
        return open_folder(receiver, alr_get_u32(value), text);
    case ALR_COPY_FOLDER_END:
        return close_folder(receiver);
    case ALR_COPY_LINK:
    case ALR_COPY_SPECIAL:
        alr_copy_skip(&receiver->report, (enum alr_copy_kind)kind, text);
        return ALR_COPY_MORE;
    default:
        return alr_copy_fail_text(&receiver->report, wrong_data);
    }
}

/* A record can come in parts. Takes the bytes up to its end. */
static enum alr_copy_state take_record(struct alr_receiver *receiver, const struct alr_chunk *chunk, size_t *taken,
                                       bool *moved)
{
    const bool header = receiver->used >= ALR_COPY_HEADER_BYTES;
    const size_t full =
        ALR_COPY_HEADER_BYTES + (header ? (size_t)alr_get_u16(receiver->record + 1) : 0);
    if (full > ALR_COPY_RECORD_BYTES) {
        return alr_copy_fail_text(&receiver->report, wrong_data);
    }
    const size_t missing = full - receiver->used;
    *taken = chunk->size < missing ? chunk->size : missing;
    alr_copy(receiver->record + receiver->used, chunk->data, *taken);
    receiver->used += *taken;
    if (receiver->used < full) {
        return ALR_COPY_MORE;
    }
    /* After the header, the size is known. A record with no value ends here. */
    return header || alr_get_u16(receiver->record + 1) == 0 ? on_record(receiver, moved) : ALR_COPY_MORE;
}

static enum alr_copy_state take_content(struct alr_receiver *receiver, const struct alr_chunk *chunk)
{
    if (!receiver->file_open || receiver->used > 0) {
        return alr_copy_fail_text(&receiver->report, wrong_data);
    }
    enum alr_disk_status status = alr_disk_replace_write(&receiver->replace, chunk->data, chunk->size);
    receiver->file_bytes += chunk->size;
    receiver->unsaved += chunk->size;
    if (status == ALR_DISK_OK && receiver->unsaved >= ALR_COPY_SAVE_BYTES) {
        receiver->unsaved = 0;
        status = alr_disk_replace_save(&receiver->replace);
    }
    return status == ALR_DISK_OK ? ALR_COPY_MORE : fail(receiver, status);
}

enum alr_copy_state alr_receiver_step(struct alr_receiver *receiver, struct alr_stream *stream, bool *moved)
{
    struct alr_chunk chunk;
    *moved = true;
    if (receiver->commit_end != 0) {
        return commit(receiver, moved);
    }
    if (!alr_stream_peek(stream, &chunk)) {
        *moved = false;
        return receiver->done ? ALR_COPY_DONE : ALR_COPY_MORE;
    }
    if (receiver->done) {
        return alr_copy_fail_text(&receiver->report, wrong_data);
    }
    size_t taken = chunk.size;
    enum alr_copy_state state = ALR_COPY_FAILED;
    if (chunk.channel == ALR_COPY_ENTRY) {
        state = take_record(receiver, &chunk, &taken, moved);
        *moved = true;
    } else if (chunk.channel == ALR_COPY_CONTENT) {
        state = take_content(receiver, &chunk);
    } else {
        state = alr_copy_fail_text(&receiver->report, wrong_data);
    }
    alr_stream_consume(stream, taken);
    return state;
}

void alr_receiver_stop(struct alr_receiver *receiver)
{
    alr_disk_replace_stop(&receiver->replace);
}
