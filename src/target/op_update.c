#include <assert.h>
#include <stdio.h>
#include <string.h>

#include "access/file_hash.h"
#include "common/bytes.h"
#include "common/program.h"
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

enum { NUMBER_BYTES = 16, MS_IN_SECOND = 1000 };

enum phase {
    PHASE_RECEIVE,
    PHASE_CHECK,
    /* The new file prints its version. So a damaged file, or one for another system, never gets into use. */
    PHASE_TRY,
    /* Everything is ready. Commands or changes of data still run. */
    PHASE_WAIT
};

static struct {
    const struct alr_request *owner; /* NULL: no update runs. */
    enum phase phase;
    bool system_sent;
    bool waits_sent;
    bool complete;
    bool holds; /* PHASE_WAIT: new commands and changes wait. */
    size_t head_used;
    size_t file; /* enum alr_new_file: the one that comes in now. */
    uint64_t left;
    uint64_t deadline;
    uint64_t next_change; /* PHASE_WAIT: the hold starts or ends. */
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
        (void)fail(request, text); /* It is always true, and this function returns false after an error. */
        return false;
    }
    if (update.owner != NULL) {
        alr_request_finish(request, ALR_STATUS_TOO_MANY, 0, "Another Controller updates the Target Tool now.");
        return false;
    }
    if (alr_program_file_installed()[0] == '\0') {
        (void)fail(request, "The path of the program file is not known."); /* As above. */
        return false;
    }
    update.owner = request;
    update.phase = PHASE_RECEIVE;
    update.system_sent = false;
    update.waits_sent = false;
    update.complete = false;
    update.holds = false;
    update.head_used = 0;
    update.file = 0;
    update.left = 0;
    update.trial.running = false;
    alr_copy(update.version, version, sizeof version);
    return true;
}

static const uint8_t *file_head(size_t file)
{
    return update.head + file * ALR_UPDATE_FILE_BYTES;
}

static bool open_file(struct alr_request *request)
{
    update.left = alr_get_u64(file_head(update.file));
    if (!alr_program_file_open((enum alr_new_file)update.file)) {
        return fail(request, "The Target Tool cannot write in the folder of its program.");
    }
    return true;
}

static bool read_head(struct alr_request *request)
{
    for (size_t i = 0; i < ALR_NEW_FILES; i++) {
        const uint64_t size = alr_get_u64(file_head(i));
        if (size == 0 || size > ALR_MAX_PROGRAM_BYTES) {
            return fail(request, "The size of the new program is wrong.");
        }
    }
    if (alr_update_failed_before(alr_server_folder(), file_head(ALR_NEW_PROGRAM) + ALR_UPDATE_SIZE_BYTES)) {
        return fail(request, "This version did not start on the Target before, so the old version came back.");
    }
    return open_file(request);
}

static bool receive_head(struct alr_request *request, const struct alr_chunk *chunk)
{
    const size_t space = sizeof update.head - update.head_used;
    const size_t part = chunk->size < space ? chunk->size : space;
    alr_copy(update.head + update.head_used, chunk->data, part);
    update.head_used += part;
    alr_stream_consume(request->stream, part);
    return update.head_used < sizeof update.head || read_head(request);
}

static bool receive_file(struct alr_request *request, const struct alr_chunk *chunk)
{
    static const char full[] = "The Target cannot save the new program. Its disk is possibly full.";
    const size_t part = chunk->size < update.left ? chunk->size : (size_t)update.left;
    if (update.file == ALR_NEW_FILES) {
        return fail(request, "The new program is longer than its size.");
    }
    if (!alr_program_file_write(chunk->data, part)) {
        return fail(request, full);
    }
    update.left -= part;
    alr_stream_consume(request->stream, part);
    if (update.left > 0) {
        return true;
    }
    if (!alr_program_file_close()) {
        return fail(request, full);
    }
    update.file++;
    return update.file == ALR_NEW_FILES || open_file(request);
}

static bool receive(struct alr_request *request)
{
    struct alr_chunk chunk;
    if (alr_stream_peek(request->stream, &chunk)) {
        return update.head_used < sizeof update.head ? receive_head(request, &chunk) : receive_file(request, &chunk);
    }
    if (!alr_stream_ended(request->stream)) {
        return false;
    }
    if (update.file < ALR_NEW_FILES) {
        return fail(request, "The new program is not complete.");
    }
    update.phase = PHASE_CHECK;
    return true;
}

/* The hash is the one of the file on the disk, and not of the received data. */
static bool hash_is_correct(size_t file)
{
    uint8_t hash[ALR_FILE_HASH_BYTES];
    uint64_t size = 0;
    _Static_assert(ALR_UPDATE_SIZE_BYTES + ALR_FILE_HASH_BYTES == ALR_UPDATE_FILE_BYTES, "A file has two fields.");
    _Static_assert((int)ALR_NEW_FILES * (int)ALR_UPDATE_FILE_BYTES == (int)ALR_UPDATE_HEAD_BYTES, "The head has two files.");
    return alr_file_hash(alr_program_file_new((enum alr_new_file)file), hash, &size) &&
           size == alr_get_u64(file_head(file)) &&
           memcmp(hash, file_head(file) + ALR_UPDATE_SIZE_BYTES, sizeof hash) == 0;
}

static bool check(struct alr_request *request)
{
    static const char *const arguments[] = {"--version", NULL};
    if (!hash_is_correct(ALR_NEW_PROGRAM) || !hash_is_correct(ALR_NEW_SCRIPT)) {
        return fail(request, "The hash of the new program is wrong.");
    }
    if (!alr_successor_start(&update.trial, alr_program_file_new(ALR_NEW_PROGRAM), arguments)) {
        return fail(request, "The new program does not start on this Target.");
    }
    update.deadline = alr_platform_now_ms() + ALR_UPDATE_START_MS;
    update.phase = PHASE_TRY;
    return true;
}

/* A test can set a shorter time. */
static uint32_t wait_seconds(void)
{
    char text[NUMBER_BYTES];
    uint32_t seconds = 0;
    return alr_platform_environment("ALR_UPDATE_WAIT_SECONDS", text, sizeof text) &&
                   alr_parse_number(text, 1, ALR_UPDATE_WAIT_SECONDS, &seconds)
               ? seconds
               : ALR_UPDATE_WAIT_SECONDS;
}

/* Starts the hold, or ends it. */
static void change_hold(void)
{
    update.holds = !update.holds;
    update.next_change = alr_platform_now_ms() + (update.holds ? ALR_UPDATE_HOLD_MS : ALR_UPDATE_PAUSE_MS);
    alr_requests_hold(update.holds);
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
    update.deadline = alr_platform_now_ms() + ((uint64_t)wait_seconds() * MS_IN_SECOND);
    change_hold();
    return true;
}

static bool wait_for_others(struct alr_request *request)
{
    static const uint8_t mark = 1;
    const uint64_t now = alr_platform_now_ms();
    if (!alr_requests_busy()) {
        update.complete = true;
        alr_request_finish(request, ALR_STATUS_OK, 0, "");
        alr_server_update();
        return true;
    }
    if (now >= update.deadline) {
        return fail(request, "Other commands did not end in time, so the old version continues. The next connection tries "
                             "the update again.");
    }
    if (now >= update.next_change) {
        change_hold();
        return true;
    }
    /* In the hold, the Broker of the new version also keeps its requests back. So they need no second try. */
    if (!update.holds && !update.waits_sent) {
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
    alr_requests_hold(false);
    update.owner = NULL;
}
