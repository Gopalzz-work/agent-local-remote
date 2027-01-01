#include <string.h>

#include "access/identity.h"
#include "access/password.h"
#include "access/trust_list.h"
#include "common/access.h"
#include "common/bytes.h"
#include "platform/uninstall.h"
#include "target/controllers.h"
#include "target/login_delay.h"
#include "target/operations_list.h"
#include "target/server.h"

/* The operations that show and change the access to this Target. The packets are in common/access.h. */

enum { VERIFIER_BYTES = 4 + ALR_SALT_BYTES + (2 * ALR_SCRAM_KEY_BYTES) };
enum { RECORD_BYTES = 1 + ALR_TLS_KEY_ID_BYTES + (2 * ALR_TIME_BYTES) + ALR_MAX_ADDRESS_BYTES };

static const char no_state[] = "The state folder of the Target cannot be used.";

static struct alr_key_id keys[ALR_MAX_TRUSTED_KEYS];
/* CONTROLLERS: the number of Controllers that were sent. */
static size_t sent[ALR_MAX_REQUESTS];

/* The key ID of the Controller that asks. False: the request is finished. */
static bool asking(struct alr_request *request, uint8_t id[ALR_TLS_KEY_ID_BYTES])
{
    if (alr_server_controller(request->stream->link, id)) {
        return true;
    }
    alr_request_finish(request, ALR_STATUS_FAILED, 0, "The Target cannot find the key of this Controller.");
    return false;
}

bool alr_introduce_start(struct alr_request *request, const uint8_t *arguments, size_t size)
{
    uint8_t id[ALR_TLS_KEY_ID_BYTES];
    if (size == 0 || size >= ALR_MAX_ADDRESS_BYTES) {
        return false;
    }
    if (asking(request, id)) {
        alr_controllers_named(id, arguments, size);
        alr_request_finish(request, ALR_STATUS_OK, 0, "");
    }
    return true;
}

bool alr_controllers_op_start(struct alr_request *request, const uint8_t *arguments, size_t size)
{
    (void)arguments;
    sent[request->slot] = 0;
    return size == 0;
}

static size_t put_time(uint8_t *to, const char *time)
{
    const size_t length = strlen(time);
    to[0] = (uint8_t)length;
    alr_copy(to + 1, time, length);
    return length + 1;
}

static bool send_controller(struct alr_request *request, const struct alr_key_id *key,
                            const uint8_t own[ALR_TLS_KEY_ID_BYTES])
{
    static const struct alr_controller_details nothing = {0};
    uint8_t record[RECORD_BYTES];
    const struct alr_controller_details *details = alr_controllers_find(key->bytes);
    if (details == NULL) {
        details = &nothing;
    }
    size_t used = 1;
    record[0] = memcmp(key->bytes, own, sizeof key->bytes) == 0 ? (uint8_t)ALR_CONTROLLER_ASKS : 0;
    alr_copy(record + used, key->bytes, sizeof key->bytes);
    used += sizeof key->bytes;
    used += put_time(record + used, details->added);
    used += put_time(record + used, details->connected);
    const size_t length = strlen(details->name);
    alr_copy(record + used, details->name, length);
    return alr_stream_send(request->stream, 0, record, used + length) > 0;
}

bool alr_controllers_op_step(struct alr_request *request)
{
    uint8_t own[ALR_TLS_KEY_ID_BYTES];
    size_t count = 0;
    if (!asking(request, own)) {
        return true;
    }
    if (!alr_trust_list(alr_server_folder(), ALR_TRUSTED_CONTROLLERS, keys, &count)) {
        alr_request_finish(request, ALR_STATUS_FAILED, 0, no_state);
        return true;
    }
    if (sent[request->slot] >= count) {
        alr_request_finish(request, ALR_STATUS_OK, 0, "");
        return true;
    }
    if (!send_controller(request, &keys[sent[request->slot]], own)) {
        return false;
    }
    sent[request->slot]++;
    return true;
}

/* The flags at the end of the arguments. False: they are wrong. */
static bool read_flags(const uint8_t *arguments, size_t size, size_t before, bool *stop_jobs)
{
    *stop_jobs = size == before + 1 && arguments[before] == (uint8_t)ALR_REMOVE_STOPS_JOBS;
    return size == before || (size == before + 1 && (arguments[before] == 0 || *stop_jobs));
}

bool alr_remove_controller_start(struct alr_request *request, const uint8_t *arguments, size_t size)
{
    uint8_t own[ALR_TLS_KEY_ID_BYTES];
    bool stop_jobs = false;
    if (!read_flags(arguments, size, ALR_TLS_KEY_ID_BYTES, &stop_jobs)) {
        return false;
    }
    if (!asking(request, own)) {
        return true;
    }
    if (memcmp(own, arguments, sizeof own) == 0) {
        alr_request_finish(request, ALR_STATUS_FAILED, 0, "A Controller removes its own access with alr remove.");
    } else if (!alr_trusted(alr_server_folder(), ALR_TRUSTED_CONTROLLERS, arguments)) {
        alr_request_finish(request, ALR_STATUS_FAILED, 0, "The Target does not know this Controller.");
    } else if (!alr_untrust(alr_server_folder(), ALR_TRUSTED_CONTROLLERS, arguments)) {
        alr_request_finish(request, ALR_STATUS_FAILED, 0, no_state);
    } else {
        /* The key is not in the list now, so no new connection is possible after this. */
        alr_server_remove(arguments, NULL);
        alr_controllers_forget(arguments);
        alr_removed_jobs_start(request, arguments, stop_jobs, 0);
    }
    return true;
}

bool alr_set_password_start(struct alr_request *request, const uint8_t *arguments, size_t size)
{
    struct alr_verifier verifier;
    if (size != VERIFIER_BYTES) {
        return false;
    }
    verifier.iterations = alr_get_u32(arguments);
    /* A small number would make each guess fast, and a Controller refuses it. */
    if (verifier.iterations < ALR_PASSWORD_ITERATIONS || verifier.iterations > ALR_MAX_PASSWORD_ITERATIONS) {
        return false;
    }
    const uint8_t *at = arguments + 4;
    alr_copy(verifier.salt, at, sizeof verifier.salt);
    at += sizeof verifier.salt;
    alr_copy(verifier.stored, at, sizeof verifier.stored);
    at += sizeof verifier.stored;
    alr_copy(verifier.server, at, sizeof verifier.server);
    const bool saved =
        alr_password_write(alr_server_folder(), &verifier) && alr_login_delay_clear(alr_server_folder());
    alr_tls_clear(&verifier, sizeof verifier);
    alr_request_finish(request, saved ? ALR_STATUS_OK : ALR_STATUS_FAILED, 0, saved ? "" : no_state);
    return true;
}

/* The key is already removed. Returns false if the removal of the Target Tool cannot start. */
static bool remove_tool(enum alr_leave_code *code)
{
    switch (alr_uninstall_start(alr_server_folder())) {
    case ALR_UNINSTALL_STARTED:
        *code = ALR_LEFT_AND_REMOVES;
        /* A login now would give access to a Target Tool that is not there a moment later. */
        alr_server_refuse_all();
        return true;
    case ALR_UNINSTALL_NOT_INSTALLED:
        *code = ALR_LEFT_NOT_INSTALLED;
        return true;
    default:
        return false;
    }
}

bool alr_leave_start(struct alr_request *request, const uint8_t *arguments, size_t size)
{
    uint8_t own[ALR_TLS_KEY_ID_BYTES];
    enum alr_leave_code code = ALR_LEFT;
    size_t count = 0;
    bool stop_jobs = false;
    if (!read_flags(arguments, size, 0, &stop_jobs)) {
        return false;
    }
    if (!asking(request, own)) {
        return true;
    }
    if (!alr_untrust(alr_server_folder(), ALR_TRUSTED_CONTROLLERS, own) ||
        !alr_trust_list(alr_server_folder(), ALR_TRUSTED_CONTROLLERS, keys, &count)) {
        alr_request_finish(request, ALR_STATUS_FAILED, 0, no_state);
        return true;
    }
    if (count == 0 && !remove_tool(&code)) {
        const bool restored = alr_trust(alr_server_folder(), ALR_TRUSTED_CONTROLLERS, own);
        alr_request_finish(request, ALR_STATUS_FAILED, 0,
                           restored ? "The removal of the Target Tool cannot start, so nothing was changed."
                                    : "The removal of the Target Tool cannot start. The access is removed.");
        return true;
    }
    alr_server_remove(own, request->stream);
    alr_controllers_forget(own);
    if (code == ALR_LEFT_AND_REMOVES) {
        alr_request_finish(request, ALR_STATUS_OK, (uint32_t)code, "");
    } else {
        alr_removed_jobs_start(request, own, stop_jobs, (uint32_t)code);
    }
    return true;
}
