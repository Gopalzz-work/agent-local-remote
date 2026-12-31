#include <assert.h>
#include <stdio.h>
#include <string.h>

#include "access/file_hash.h"
#include "common/bytes.h"
#include "common/release.h"
#include "common/update.h"
#include "platform/platform.h"
#include "platform/program_file.h"
#include "platform/successor.h"
#include "target/operations_list.h"
#include "target/requests.h"
#include "target/server.h"
#include "target/update_run.h"

/* Receives a new version of the Target Tool. The packets are in common/update.h. */

enum phase {
    PHASE_RECEIVE,
    PHASE_CHECK,
    /* The new file prints its version. So a damaged file, or one for another system, never gets into use. */
    PHASE_TRY,
    /* Everything is ready. Other requests still run. */
    PHASE_WAIT
};

static struct {
    const struct alr_request *owner; /* NULL: no update runs. */
    enum phase phase;
    bool system_sent;
    bool waits_sent;
    bool complete;
    size_t head_used;
    uint64_t left;
    uint64_t deadline;
    struct alr_successor trial;
    char version[ALR_MAX_VERSION_BYTES];
    uint8_t head[ALR_UPDATE_HEAD_BYTES];
} update;

static bool fail(struct alr_request *request, const char *text)
{
    alr_request_finish(request, ALR_STATUS_FAILED, 0, text);
    return true;
}

bool alr_update_start(struct alr_request *request, const uint8_t *arguments, size_t size)
{
    char text[ALR_MAX_RESULT_TEXT_BYTES];
    char version[ALR_MAX_VERSION_BYTES];
    if (size == 0 || size >= sizeof version) {
        return false;
    }
    alr_copy(version, arguments, size);
    version[size] = '\0';
    if (!alr_release_newer(version, alr_release())) {
        (void)snprintf(text, sizeof text, "The Target Tool has version %s. Only a newer version can replace it.",
                       alr_release()); /* It always fits. */
        (void)fail(request, text);
        return false;
    }
    if (update.owner != NULL) {
        alr_request_finish(request, ALR_STATUS_TOO_MANY, 0, "Another Controller updates the Target Tool now.");
        return false;
    }
    if (alr_program_file_installed()[0] == '\0') {
        (void)fail(request, "The path of the program file is not known.");
        return false;
    }
    update.owner = request;
    update.phase = PHASE_RECEIVE;
    update.system_sent = false;
    update.waits_sent = false;
    update.complete = false;
    update.head_used = 0;
    update.left = 0;
    update.trial.running = false;
    alr_copy(update.version, version, sizeof version);
    return true;
}

static bool read_head(struct alr_request *request)
{
    update.left = alr_get_u64(update.head);
    if (update.left == 0 || update.left > ALR_MAX_PROGRAM_BYTES) {
        return fail(request, "The size of the new program is wrong.");
    }
    if (alr_update_failed_before(alr_server_folder(), update.head + ALR_UPDATE_SIZE_BYTES)) {
        return fail(request, "This version did not start on the Target before, so the old version came back.");
    }
    if (!alr_program_file_open()) {
        return fail(request, "The Target Tool cannot write in the folder of its program.");
    }
    return true;
}

static bool receive(struct alr_request *request)
{
    struct alr_chunk chunk;
    if (alr_stream_peek(request->stream, &chunk)) {
        if (update.head_used < sizeof update.head) {
            const size_t space = sizeof update.head - update.head_used;
            const size_t part = chunk.size < space ? chunk.size : space;
            alr_copy(update.head + update.head_used, chunk.data, part);
            update.head_used += part;
            alr_stream_consume(request->stream, part);
            return update.head_used < sizeof update.head || read_head(request);
        }
        if (chunk.size > update.left) {
            return fail(request, "The new program is longer than its size.");
        }
        if (!alr_program_file_write(chunk.data, chunk.size)) {
            return fail(request, "The Target cannot save the new program. Its disk is possibly full.");
        }
        update.left -= chunk.size;
        alr_stream_consume(request->stream, chunk.size);
        return true;
    }
    if (!alr_stream_ended(request->stream)) {
        return false;
    }
    if (update.head_used < sizeof update.head || update.left > 0) {
        return fail(request, "The new program is not complete.");
    }
    if (!alr_program_file_close()) {
        return fail(request, "The Target cannot save the new program. Its disk is possibly full.");
    }
    update.phase = PHASE_CHECK;
    return true;
}

/* The hash is the one of the file on the disk, and not of the received data. */
static bool check(struct alr_request *request)
{
    static const char *const arguments[] = {"--version", NULL};
    uint8_t hash[ALR_FILE_HASH_BYTES];
    uint64_t size = 0;
    _Static_assert(ALR_UPDATE_SIZE_BYTES + ALR_FILE_HASH_BYTES == ALR_UPDATE_HEAD_BYTES, "The head has two fields.");
    if (!alr_file_hash(alr_program_file_new(), hash, &size) || size != alr_get_u64(update.head) ||
        memcmp(hash, update.head + ALR_UPDATE_SIZE_BYTES, sizeof hash) != 0) {
        return fail(request, "The hash of the new program is wrong.");
    }
    if (!alr_successor_start(&update.trial, alr_program_file_new(), arguments)) {
        return fail(request, "The new program does not start on this Target.");
    }
    update.deadline = alr_platform_now_ms() + ALR_UPDATE_START_MS;
    update.phase = PHASE_TRY;
    return true;
}

static bool try_program(struct alr_request *request)
{
    char expected[ALR_SUCCESSOR_LINE_BYTES];
    uint32_t code = 0;
    if (!alr_successor_ended(&update.trial, 0, &code)) {
        return alr_platform_now_ms() >= update.deadline && fail(request, "The new program does not answer.");
    }
    const char *line = alr_successor_line(&update.trial);
    (void)snprintf(expected, sizeof expected, "alr-target %s", update.version); /* It always fits. */
    if (code != 0 || line == NULL || strcmp(line, expected) != 0) {
        return fail(request, "The new program does not start on this Target, or it has another version.");
    }
    update.phase = PHASE_WAIT;
    return true;
}

static bool wait_for_others(struct alr_request *request)
{
    static const uint8_t mark = 1;
    if (alr_requests_only(request)) {
        update.complete = true;
        alr_request_finish(request, ALR_STATUS_OK, 0, "");
        alr_server_update();
        return true;
    }
    if (!update.waits_sent) {
        update.waits_sent = alr_stream_send(request->stream, ALR_UPDATE_WAITS, &mark, sizeof mark) > 0;
        return update.waits_sent;
    }
    return false;
}

bool alr_update_step(struct alr_request *request)
{
    if (!update.system_sent) {
        const char *system = alr_program_file_system();
        update.system_sent =
            alr_stream_send(request->stream, ALR_UPDATE_SYSTEM, (const uint8_t *)system, strlen(system)) > 0;
        return update.system_sent;
    }
    switch (update.phase) {
    case PHASE_RECEIVE:
        return receive(request);
    case PHASE_CHECK:
        return check(request);
    case PHASE_TRY:
        return try_program(request);
    default:
        return wait_for_others(request);
    }
}

void alr_update_stop(struct alr_request *request)
{
    assert(update.owner == request);
    (void)request;
    alr_successor_stop(&update.trial);
    if (!update.complete) {
        alr_program_file_discard();
    }
    update.owner = NULL;
}
