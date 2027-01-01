#include "broker/relays.h"

#include <assert.h>
#include <stdio.h>
#include <string.h>

#include "broker/operations.h"
#include "broker/targets.h"
#include "common/bytes.h"
#include "common/release.h"
#include "platform/io.h"
#include "platform/platform.h"

/* The OPEN packet of a local connection: the operation, the length of the name or address of the Target,
 * this text, and the arguments. The Target gets only the operation and the arguments. */
enum { OPERATION_BYTES = 2, OPEN_FIXED_BYTES = 3 };

struct relay {
    struct alr_stream *local;   /* NULL: this entry is free. */
    struct alr_target *target;  /* NULL: the Broker does the operation. */
    struct alr_stream *remote;  /* NULL: the connection to the Target is not ready. */
    uint32_t connection;        /* The connection of the Target that <remote> belongs to. */
    uint16_t operation;
    bool end_sent;
    bool finished;
    char key[ALR_KEY_TEXT_BYTES]; /* The key that the Target must have. "": its address is new. */
    struct alr_result result;
};

static struct relay relays[ALR_MAX_RELAYS];
/* The request that gets the first turn. It changes, so that no request is always the last one. */
static size_t first;

static void finish(struct relay *relay, enum alr_status status, const char *text)
{
    relay->finished = true;
    relay->result.status = (uint32_t)status;
    relay->result.code = 0;
    /* A text that is too long is cut. */
    (void)snprintf(relay->result.text, sizeof relay->result.text, "%s", text);
}

static void start(struct relay *relay, uint64_t now)
{
    struct alr_chunk open;
    const char *problem = NULL;
    if (!alr_stream_peek(relay->local, &open) || open.size < OPEN_FIXED_BYTES ||
        open.size - OPEN_FIXED_BYTES < open.data[OPERATION_BYTES]) {
        finish(relay, ALR_STATUS_BAD_REQUEST, "The request is not complete.");
        return;
    }
    const size_t length = open.data[OPERATION_BYTES];
    relay->operation = alr_get_u16(open.data);
    if (length == 0) {
        alr_broker_operation(relay->operation, &relay->result);
        relay->finished = true;
        return;
    }
    relay->target =
        alr_target_join((const char *)open.data + OPEN_FIXED_BYTES, length, now, relay->key, &problem);
    if (problem != NULL) {
        finish(relay, ALR_STATUS_BAD_REQUEST, problem);
    } else if (relay->target == NULL) {
        finish(relay, ALR_STATUS_NO_CONNECTION, "The Broker cannot start one more connection.");
    }
}

bool alr_relays_accept(struct alr_link *local, uint64_t now)
{
    bool started = false;
    for (size_t i = 0; i < ALR_MAX_RELAYS; i++) {
        if (relays[i].local != NULL) {
            continue;
        }
        struct alr_stream *stream = alr_stream_accept(local);
        if (stream == NULL) {
            break;
        }
        relays[i].local = stream;
        relays[i].target = NULL;
        relays[i].remote = NULL;
        relays[i].end_sent = false;
        relays[i].finished = false;
        start(&relays[i], now);
        started = true;
    }
    return started;
}

/* The address belongs to another Target. The key of the PC that answered was not accepted. */
static void finish_different(struct relay *relay, const char *address)
{
    const struct alr_known_target *owner = &relay->target->owner;
    const bool named = owner->name[0] != '\0';
    char name[ALR_MAX_NAME_CHARS + 1];
    char text[ALR_MAX_RESULT_TEXT_BYTES];
    /* 16 characters of the key are sufficient for a person. */
    (void)snprintf(name, sizeof name, "%.*s", named ? (int)ALR_MAX_NAME_CHARS : 16,
                   named ? owner->name : owner->key);
    /* A text that is too long is cut. */
    (void)snprintf(text, sizeof text,
                   "%s: A different PC answers at the address of the Target %s. The operation did not start. "
                   "If %s has a new address, use that address. If the different PC is correct, use alr connect with "
                   "this address.",
                   address, name, name);
    finish(relay, ALR_STATUS_DIFFERENT_TARGET, text);
}

/* Reports why the connection to the Target ended. */
static void finish_lost(struct relay *relay)
{
    const struct alr_target *target = relay->target;
    char text[ALR_MAX_RESULT_TEXT_BYTES];
    const char *reason = target->secure.reason == NULL ? "The connection was lost." : target->secure.reason;
    char address[ALR_ADDRESS_TEXT_BYTES];
    enum alr_status status = relay->remote == NULL ? ALR_STATUS_NO_CONNECTION : ALR_STATUS_CONNECTION_LOST;
    alr_address_text(&target->address, address);
    /* A request that already started was on an old connection to the correct PC. */
    if (target->different && relay->remote == NULL) {
        finish_different(relay, address);
        return;
    }
    if (target->secure.refused) {
        status = ALR_STATUS_ACCESS_REFUSED;
        reason = "The Target does not know the key of this Controller. Use alr connect.";
    } else if (target->unknown) {
        status = ALR_STATUS_UNKNOWN_TARGET;
        reason = "The Controller does not know the key of this Target. Use alr connect.";
    }
    /* A text that is too long is cut. */
    (void)snprintf(text, sizeof text, "%s: %s", address, reason);
    relay->remote = NULL; /* It ended with the connection. */
    finish(relay, status, text);
}

static bool open_remote(struct relay *relay)
{
    static uint8_t content[ALR_BLOCK_BYTES];
    struct alr_chunk open;
    if (!alr_stream_peek(relay->local, &open) || open.size > sizeof content) {
        assert(false); /* start() checked it. */
        return false;
    }
    const size_t skip = OPEN_FIXED_BYTES + (size_t)open.data[OPERATION_BYTES];
    alr_copy(content, open.data, OPERATION_BYTES);
    alr_copy(content + OPERATION_BYTES, open.data + skip, open.size - skip);
    relay->remote =
        alr_stream_open(&relay->target->secure.link, content, OPERATION_BYTES + (open.size - skip));
    if (relay->remote == NULL) {
        return false;
    }
    relay->connection = relay->target->connection;
    alr_stream_consume(relay->local, open.size);
    return true;
}

/* The stream ended with its connection. The Target can already have a new connection. */
static bool lost_remote(const struct relay *relay)
{
    return relay->remote != NULL && (relay->target->secure.phase == ALR_SECURE_CLOSED ||
                                     relay->connection != relay->target->connection);
}

/* An old Target Tool does not know why it is still old. */
static void explain_old_version(struct relay *relay)
{
    const struct alr_target *target = relay->target;
    if (relay->result.status == ALR_STATUS_UNKNOWN_OPERATION && target->update.problem[0] != '\0') {
        /* A text that is too long is cut. */
        (void)snprintf(relay->result.text, sizeof relay->result.text,
                       "The Target Tool has version %s, which does not know this operation. The update to version %s "
                       "was not possible: %s",
                       target->secure.link.version, alr_release(), target->update.problem);
    }
}

static bool copy_chunk(struct alr_stream *from, struct alr_stream *to)
{
    struct alr_chunk chunk;
    if (!alr_stream_peek(from, &chunk)) {
        return false;
    }
    const size_t sent = alr_stream_send(to, chunk.channel, chunk.data, chunk.size);
    alr_stream_consume(from, sent);
    return sent > 0;
}

/* The Target removed the key of this Controller, so the Controller forgets the Target too. */
static void on_leave(struct relay *relay)
{
    if (!alr_target_forget(relay->target)) {
        relay->result.status = ALR_STATUS_FAILED;
        /* The text always fits. */
        (void)snprintf(relay->result.text, sizeof relay->result.text,
                       "The Target removed the access, but the lists trusted_targets and known_targets in the state "
                       "folder of this Controller cannot be changed.");
    }
}

static bool transfer(struct relay *relay)
{
    if (alr_stream_canceled(relay->local)) {
        alr_stream_cancel(relay->remote);
    }
    const struct alr_result *result = alr_stream_result(relay->remote);
    if (result != NULL) {
        relay->result = *result;
        relay->finished = true;
        explain_old_version(relay);
        if (result->status == ALR_STATUS_RESTARTS) {
            alr_update_by_other(&relay->target->update, alr_platform_now_ms());
        }
        if (relay->operation == ALR_OPERATION_LEAVE && result->status == ALR_STATUS_OK) {
            on_leave(relay);
        }
        return true;
    }
    bool moved = copy_chunk(relay->local, relay->remote);
    if (!relay->end_sent && alr_stream_ended(relay->local) && alr_stream_end(relay->remote)) {
        relay->end_sent = true;
        moved = true;
    }
    return copy_chunk(relay->remote, relay->local) || moved;
}

/* Gives back what the request uses, but not its local stream. */
static void free_remote(struct relay *relay)
{
    if (lost_remote(relay)) {
        /* It ended with the connection. Another request can already use its place. */
        relay->remote = NULL;
    }
    if (relay->remote != NULL) {
        alr_stream_release(relay->remote);
        relay->remote = NULL;
    }
    if (relay->target != NULL) {
        alr_target_leave(relay->target);
        relay->target = NULL;
    }
}

static bool step(struct relay *relay)
{
    if (relay->finished) {
        free_remote(relay);
        if (!alr_stream_finish(relay->local, &relay->result)) {
            return false;
        }
        relay->local = NULL;
        return true;
    }
    if (lost_remote(relay) || (relay->remote == NULL && alr_target_lost(relay->target))) {
        if (relay->remote != NULL && relay->connection == relay->target->connection &&
            relay->target->secure.io != NULL) {
            /* This is the last turn. Data can wait in front of the result. The window of the stream limits the loop. */
            while (copy_chunk(relay->remote, relay->local)) {
            }
            if (alr_stream_result(relay->remote) != NULL) {
                return transfer(relay);
            }
        }
        finish_lost(relay);
        return true;
    }
    if (relay->remote != NULL) {
        return transfer(relay);
    }
    if (alr_stream_canceled(relay->local)) {
        finish(relay, ALR_STATUS_CANCELED, "The request was canceled.");
        return true;
    }
    if (!alr_target_ready(relay->target)) {
        return false;
    }
    /* The list of known Targets can change while a connection starts. */
    if (relay->key[0] != '\0' && strcmp(relay->key, relay->target->key) != 0) {
        finish(relay, ALR_STATUS_DIFFERENT_TARGET,
               "The Target of this address changed now. The operation did not start.");
        return true;
    }
    return open_remote(relay);
}

bool alr_relays_step(void)
{
    bool moved = false;
    first = (first + 1) % ALR_MAX_RELAYS;
    for (size_t i = 0; i < ALR_MAX_RELAYS; i++) {
        struct relay *relay = &relays[(first + i) % ALR_MAX_RELAYS];
        if (relay->local != NULL) {
            moved = step(relay) || moved;
        }
    }
    return moved;
}

void alr_relays_drop(const struct alr_link *local)
{
    for (size_t i = 0; i < ALR_MAX_RELAYS; i++) {
        if (relays[i].local != NULL && relays[i].local->link == local) {
            free_remote(&relays[i]);
            relays[i].local = NULL;
        }
    }
}

bool alr_relays_busy(void)
{
    for (size_t i = 0; i < ALR_MAX_RELAYS; i++) {
        if (relays[i].local != NULL) {
            return true;
        }
    }
    return false;
}
