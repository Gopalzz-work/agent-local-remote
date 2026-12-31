#include "broker/updates.h"

#include <assert.h>
#include <stdio.h>
#include <string.h>

#include "access/file_hash.h"
#include "common/bytes.h"
#include "common/operations.h"
#include "common/release.h"
#include "common/safe_text.h"
#include "common/update.h"
#include "platform/copy.h"

enum { SEND_BLOCKS = 4, OPERATION_BYTES = 2 };

struct system {
    const char *folder;
    const char *program;
    const char *script;
};

/* The same folders as in cli/cmd_kit.c. */
static const struct system systems[] = {
    {"windows-x64", "alr-target.exe", "setup.ps1"},
    {"linux-x64", "alr-target", "setup.sh"},
    {"linux-arm64", "alr-target", "setup.sh"},
};

void alr_update_reset(struct alr_update *update)
{
    alr_disk_close(&update->file);
    update->phase = ALR_UPDATE_NEW;
    update->stream = NULL;
    update->tries = 0;
    update->new_connection = false;
    update->problem[0] = '\0';
}

static void end(struct alr_update *update, const char *problem)
{
    if (update->stream != NULL) {
        alr_stream_release(update->stream);
        update->stream = NULL;
    }
    alr_disk_close(&update->file);
    update->phase = ALR_UPDATE_OVER;
    /* A text that is too long is cut. */
    (void)snprintf(update->problem, sizeof update->problem, "%.*s", (int)sizeof update->problem - 1, problem);
    alr_safe_text(update->problem, ALR_SAFE_SENTENCE);
    (void)fprintf(stderr, "update: %s\n", update->problem); /* Only for the log. */
}

static bool ask(struct alr_update *update, struct alr_link *link)
{
    uint8_t content[OPERATION_BYTES + ALR_MAX_VERSION_BYTES];
    const char *version = alr_release();
    const size_t length = strlen(version);
    if (!alr_release_newer(version, link->version) || update->tries == ALR_UPDATE_TRIES) {
        update->phase = ALR_UPDATE_OVER;
        return true;
    }
    alr_put_u16(content, ALR_OPERATION_UPDATE);
    alr_copy(content + OPERATION_BYTES, version, length);
    update->stream = alr_stream_open(link, content, OPERATION_BYTES + length);
    if (update->stream == NULL) {
        return false; /* The next pass tries it again. */
    }
    update->tries++;
    update->phase = ALR_UPDATE_ASKS;
    return true;
}

/* The name comes from the Target, so only a known name becomes a part of the path. */
static bool find_files(const struct alr_chunk *name, char program[ALR_MAX_PATH_BYTES], char script[ALR_MAX_PATH_BYTES])
{
    char kit[ALR_MAX_PATH_BYTES];
    char folder[ALR_MAX_PATH_BYTES];
    for (size_t i = 0; i < sizeof systems / sizeof systems[0]; i++) {
        if (strlen(systems[i].folder) == name->size && memcmp(systems[i].folder, name->data, name->size) == 0) {
            return alr_copy_source("kit", kit, sizeof kit) &&
                   alr_path_join(kit, systems[i].folder, folder, sizeof folder) &&
                   alr_path_join(folder, systems[i].program, program, ALR_MAX_PATH_BYTES) &&
                   alr_path_join(kit, systems[i].script, script, ALR_MAX_PATH_BYTES);
        }
    }
    return false;
}

static bool put_head(uint8_t *head, const char *path)
{
    uint64_t size = 0;
    if (!alr_file_hash(path, head + ALR_UPDATE_SIZE_BYTES, &size)) {
        return false;
    }
    alr_put_u64(head, size);
    return true;
}

/* The answer to the question: the system of the Target. */
static void open_program(struct alr_update *update, const struct alr_chunk *name)
{
    char path[ALR_MAX_PATH_BYTES];
    char text[ALR_MAX_RESULT_TEXT_BYTES];
    if (!find_files(name, path, update->script) || !put_head(update->block, path) ||
        !put_head(update->block + ALR_UPDATE_FILE_BYTES, update->script) ||
        alr_disk_open(path, &update->file) != ALR_DISK_OK) {
        /* A text that is too long is cut. */
        (void)snprintf(text, sizeof text, "The folder kit beside alr has no program or no setup script for the system %.*s.",
                       (int)(name->size < ALR_MAX_ADDRESS_BYTES ? name->size : 0), (const char *)name->data);
        end(update, text);
        return;
    }
    update->script_follows = true;
    update->block_size = ALR_UPDATE_HEAD_BYTES;
    update->phase = ALR_UPDATE_SENDS;
}

/* The setup script follows the program. After it, no file is open. */
static bool next_file(struct alr_update *update)
{
    alr_disk_close(&update->file);
    if (!update->script_follows) {
        return true;
    }
    update->script_follows = false;
    return alr_disk_open(update->script, &update->file) == ALR_DISK_OK;
}

static bool send_program(struct alr_update *update)
{
    bool moved = false;
    for (int i = 0; i < SEND_BLOCKS && update->file.open; i++) {
        if (update->block_size > 0) {
            if (alr_stream_send(update->stream, 0, update->block, update->block_size) == 0) {
                return moved;
            }
            update->block_size = 0;
            moved = true;
        }
        if (alr_disk_read(&update->file, update->block, sizeof update->block, &update->block_size) != ALR_DISK_OK ||
            (update->block_size == 0 && !next_file(update))) {
            end(update, "The program for the Target cannot be read.");
            return true;
        }
    }
    return moved;
}

/* The end of the file closes it. After that, the END packet can wait for space. */
static bool finish_sending(struct alr_update *update)
{
    if (update->file.open || !alr_stream_end(update->stream)) {
        return false;
    }
    update->phase = ALR_UPDATE_SENT;
    return true;
}

static bool receive(struct alr_update *update)
{
    struct alr_chunk chunk;
    if (!alr_stream_peek(update->stream, &chunk)) {
        return false;
    }
    if (chunk.channel == ALR_UPDATE_SYSTEM && update->phase == ALR_UPDATE_ASKS) {
        open_program(update, &chunk);
        if (update->stream == NULL) {
            return true; /* The problem ended the stream. */
        }
    } else if (chunk.channel == ALR_UPDATE_WAITS) {
        update->phase = ALR_UPDATE_LATER;
    }
    alr_stream_consume(update->stream, chunk.size);
    return true;
}

static void wait_for_restart(struct alr_update *update, uint64_t now)
{
    update->phase = ALR_UPDATE_RESTARTS;
    update->new_connection = false;
    update->deadline = now + ALR_UPDATE_RESTART_MS;
    update->next_try = now;
}

static void take_result(struct alr_update *update, const struct alr_result *result, uint64_t now)
{
    if (result->status == ALR_STATUS_OK) {
        alr_stream_release(update->stream);
        update->stream = NULL;
        wait_for_restart(update, now);
        return;
    }
    const struct alr_result copy = *result; /* The stream ends now. */
    end(update, copy.text);
}

bool alr_update_work(struct alr_update *update, struct alr_link *link, uint64_t now)
{
    if (update->phase == ALR_UPDATE_NEW || (update->phase == ALR_UPDATE_RESTARTS && update->new_connection)) {
        return ask(update, link);
    }
    if (update->phase == ALR_UPDATE_RESTARTS && now >= update->deadline) {
        end(update, "The Target did not end the connection for its new version.");
        return true;
    }
    if (update->stream == NULL) {
        return false;
    }
    if (receive(update)) {
        return true;
    }
    const struct alr_result *result = alr_stream_result(update->stream);
    if (result != NULL) {
        take_result(update, result, now);
        return true;
    }
    if (update->phase != ALR_UPDATE_SENDS) {
        return false;
    }
    const bool moved = send_program(update);
    return (update->phase == ALR_UPDATE_SENDS && finish_sending(update)) || moved;
}

void alr_update_disconnected(struct alr_update *update)
{
    update->stream = NULL;
    alr_disk_close(&update->file);
    if (update->phase != ALR_UPDATE_RESTARTS) {
        update->phase = ALR_UPDATE_OVER;
    }
    update->new_connection = false;
}

bool alr_update_holds(const struct alr_update *update)
{
    return update->phase != ALR_UPDATE_LATER && update->phase != ALR_UPDATE_OVER;
}

bool alr_update_reconnects(const struct alr_update *update)
{
    return update->phase == ALR_UPDATE_RESTARTS;
}

void alr_update_by_other(struct alr_update *update, uint64_t now)
{
    /* In each other phase, this Broker has its own request for an update, and its result comes too. */
    if (update->phase == ALR_UPDATE_OVER) {
        wait_for_restart(update, now);
    }
}

void alr_update_stop_waiting(struct alr_update *update)
{
    update->phase = ALR_UPDATE_OVER;
}

bool alr_update_try_now(struct alr_update *update, uint64_t now)
{
    assert(update->phase == ALR_UPDATE_RESTARTS);
    if (now >= update->deadline) {
        update->phase = ALR_UPDATE_OVER;
        return false;
    }
    if (now < update->next_try) {
        return false;
    }
    update->next_try = now + ALR_UPDATE_RETRY_MS;
    update->new_connection = true;
    return true;
}
