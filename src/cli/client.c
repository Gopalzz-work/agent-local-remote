#include "cli/client.h"

#include <assert.h>
#include <string.h>

#include "common/bytes.h"
#include "common/endpoint.h"
#include "common/program.h"
#include "common/release.h"
#include "link/local.h"
#include "platform/files.h"
#include "platform/io.h"

enum { STREAMS = 2, CONNECT_POLL_MS = 10, OPEN_FIXED_BYTES = 3 };

static struct alr_stream streams[STREAMS];
static struct alr_local broker;
static bool as_root;

/* One try. It fails if no Broker listens. <endpoint> gets the name of the connection. */
static bool connect_to(const char *folder, char endpoint[ALR_MAX_PATH_BYTES])
{
    char path[ALR_MAX_PATH_BYTES];
    size_t size = 0;
    if (!alr_path_join(folder, ALR_ENDPOINT_FILE, path, sizeof path) ||
        alr_file_read(path, (uint8_t *)endpoint, ALR_MAX_PATH_BYTES - 1, &size) != ALR_FILE_OK) {
        return false;
    }
    endpoint[size] = '\0';
    struct alr_io *io = alr_io_connect_local(endpoint);
    if (io == NULL) {
        return false;
    }
    alr_local_open(&broker, io, true, streams, STREAMS);
    /* A Broker that stops now can accept the connection, but it does not say HELLO. */
    const uint64_t end = alr_platform_now_ms() + ALR_CONNECT_MS;
    while (!broker.link.hello_received && !alr_local_failed(&broker) && alr_platform_now_ms() < end) {
        alr_io_wait(alr_local_step(&broker) ? 0 : ALR_LOOP_MS);
    }
    if (broker.link.hello_received) {
        return true;
    }
    alr_local_close(&broker);
    return false;
}

static bool connect_once(const char *folder)
{
    char endpoint[ALR_MAX_PATH_BYTES];
    return connect_to(folder, endpoint);
}

static bool state_folder(char *folder, size_t size)
{
    if (!alr_state_folder(folder, size)) {
        (void)alr_program_error("ALR_STATE_DIR must be a full path."); /* The caller gives the exit code. */
        return false;
    }
    return alr_io_start_small();
}

/* Only one CLI at a time calls this function. */
static bool start_broker(const char *folder)
{
    const uint64_t start = alr_platform_now_ms();
    uint64_t next_start = start;
    uint64_t now = start;
    while (now < start + ALR_BROKER_START_MS) {
        if (connect_once(folder)) {
            return true;
        }
        /* An old Broker can stop at this moment, so one start is not always sufficient. */
        if (now >= next_start) {
            if (!alr_platform_start_background("alr-broker", "run")) {
                break;
            }
            next_start = now + ALR_BROKER_RETRY_MS;
        }
        alr_platform_sleep_ms(CONNECT_POLL_MS);
        now = alr_platform_now_ms();
    }
    return false;
}

/* A Broker of an older version can still run after an update of alr. It ends if no other program uses it. If
 * another one does, it stays, and this program uses it too. An older CLI never ends a newer Broker. */
static bool keep_broker(void)
{
    if (!alr_release_newer(alr_release(), broker.link.version)) {
        return true;
    }
    struct alr_stream *stream = alr_client_request(ALR_OPERATION_REPLACE_BROKER, "", NULL, 0);
    if (stream == NULL) {
        return true;
    }
    while (alr_stream_result(stream) == NULL && alr_client_turn(false)) {
    }
    const struct alr_result *result = alr_stream_result(stream);
    if (result != NULL && result->status != ALR_STATUS_OK) {
        alr_stream_release(stream);
        return true;
    }
    alr_local_close(&broker);
    return false;
}

bool alr_client_open(void)
{
    char folder[ALR_MAX_PATH_BYTES];
    char path[ALR_MAX_PATH_BYTES];
    struct alr_lock lock;
    if (!state_folder(folder, sizeof folder)) {
        return false;
    }
    if (connect_once(folder) && keep_broker()) {
        return true;
    }
    if (!alr_folder_create(folder) || !alr_path_join(folder, ALR_BROKER_START_FILE, path, sizeof path) ||
        !alr_file_lock(path, ALR_BROKER_START_MS, &lock)) {
        (void)alr_program_error("The state folder cannot be used."); /* The caller gives the exit code. */
        return false;
    }
    const bool connected = start_broker(folder);
    alr_file_unlock(&lock);
    if (!connected) {
        (void)alr_program_error("The Broker did not start. See " ALR_BROKER_ERROR_FILE
                                " in the state folder."); /* The caller gives the exit code. */
    }
    return connected;
}

bool alr_client_try(char endpoint[ALR_MAX_PATH_BYTES])
{
    char folder[ALR_MAX_PATH_BYTES];
    return state_folder(folder, sizeof folder) && connect_to(folder, endpoint);
}

/* True if no Broker runs. */
static bool lock_is_free(const char *folder, uint32_t wait_ms)
{
    char path[ALR_MAX_PATH_BYTES];
    struct alr_lock lock;
    if (!alr_path_join(folder, ALR_BROKER_LOCK_FILE, path, sizeof path) ||
        !alr_file_lock(path, wait_ms, &lock)) {
        return false;
    }
    alr_file_unlock(&lock);
    return true;
}

bool alr_client_open_existing(bool *running)
{
    char folder[ALR_MAX_PATH_BYTES];
    *running = false;
    if (!state_folder(folder, sizeof folder) || !alr_folder_create(folder)) {
        return false;
    }
    const uint64_t end = alr_platform_now_ms() + ALR_BROKER_START_MS;
    while (alr_platform_now_ms() < end) {
        if (connect_once(folder)) {
            *running = true;
            return true;
        }
        if (lock_is_free(folder, 0)) {
            return true;
        }
        alr_platform_sleep_ms(CONNECT_POLL_MS); /* The Broker starts or stops at this moment. */
    }
    (void)alr_program_error("The Broker does not answer."); /* The caller gives the exit code. */
    return false;
}

bool alr_client_wait_for_end(void)
{
    char folder[ALR_MAX_PATH_BYTES];
    return alr_state_folder(folder, sizeof folder) && lock_is_free(folder, ALR_BROKER_STOP_MS);
}

bool alr_client_root_option(const char *option)
{
    const bool root = strcmp(option, "--root") == 0;
    as_root = as_root || root;
    return root;
}

bool alr_client_only_root(const struct alr_arguments *arguments, int count)
{
    return arguments->count == count ||
           (arguments->count == count + 1 && alr_client_root_option(arguments->values[count]));
}

struct alr_stream *alr_client_request(uint16_t operation, const char *target, const uint8_t *arguments,
                                      size_t size)
{
    static uint8_t content[ALR_BLOCK_BYTES];
    const size_t length = strlen(target);
    const bool root = as_root && length > 0; /* An operation of the Broker has no target. */
    const size_t extra = root ? sizeof(uint16_t) : 0;
    if (length > UINT8_MAX || size > sizeof content - OPEN_FIXED_BYTES - length - extra) {
        (void)alr_program_error("The request is too long."); /* The caller gives the exit code. */
        return NULL;
    }
    alr_put_u16(content, root ? (uint16_t)ALR_OPERATION_AS_ROOT : operation);
    content[2] = (uint8_t)length;
    alr_copy(content + OPEN_FIXED_BYTES, target, length);
    if (root) {
        alr_put_u16(content + OPEN_FIXED_BYTES + length, operation);
    }
    if (size > 0) {
        alr_copy(content + OPEN_FIXED_BYTES + length + extra, arguments, size);
    }
    return alr_stream_open(&broker.link, content, OPEN_FIXED_BYTES + length + extra + size);
}

bool alr_client_turn(bool moved)
{
    const bool more = alr_local_step(&broker);
    alr_io_wait(moved || more ? 0 : ALR_LOOP_MS);
    return !alr_local_failed(&broker);
}

const struct alr_result *alr_client_wait(const struct alr_stream *stream)
{
    assert(stream != NULL);
    const struct alr_result *result = alr_stream_result(stream);
    while (result == NULL && alr_client_turn(false)) {
        result = alr_stream_result(stream);
    }
    return result;
}

int alr_client_report(const struct alr_result *result)
{
    assert(result != NULL && result->status != ALR_STATUS_OK);
    return alr_program_error(result->text[0] == '\0' ? "The request failed." : result->text);
}

int alr_client_report_lost(void)
{
    return alr_program_error("The connection to the Broker was lost.");
}

void alr_client_close(void)
{
    if (broker.io != NULL) {
        alr_local_close(&broker);
    }
    alr_io_stop();
}
