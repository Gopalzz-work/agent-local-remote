#include "broker/targets.h"

#include <assert.h>
#include <stdio.h>
#include <string.h>

#include "access/identity.h"
#include "access/trust_list.h"
#include "common/bytes.h"
#include "platform/io.h"
#include "platform/platform.h"

/* A canceled request keeps its stream until the Target answers. */
enum { SPARE_STREAMS = 32 };

static struct alr_target targets[ALR_MAX_TARGETS];
static struct alr_stream streams[ALR_MAX_RELAYS + SPARE_STREAMS];
static struct alr_tls_context tls;
static const char *state_folder;

bool alr_targets_start(const char *folder)
{
    struct alr_tls_identity identity;
    state_folder = folder;
    if (!alr_identity_open(folder, &identity)) {
        return false;
    }
    const bool ready = alr_tls_context_open(&tls, ALR_TLS_CONTROLLER, &identity);
    alr_tls_identity_free(&identity);
    return ready;
}

void alr_targets_stop(void)
{
    for (size_t i = 0; i < ALR_MAX_TARGETS; i++) {
        if (targets[i].used && targets[i].secure.io != NULL) {
            alr_secure_close(&targets[i].secure);
        }
        targets[i].used = false;
    }
    alr_tls_context_close(&tls);
}

static bool usable(const struct alr_target *target)
{
    return target->used && ((target->secure.phase != ALR_SECURE_CLOSED &&
                             target->secure.phase != ALR_SECURE_STOPPING) ||
                            alr_update_reconnects(&target->update));
}

static bool connect(struct alr_target *target, const struct alr_address *address, uint64_t now)
{
    struct alr_io *io = alr_io_connect_tcp(address->host, address->port);
    target->connection++;
    /* Another PC can answer after a restart, so each connection proves its key again. */
    target->different = false;
    target->key[0] = '\0';
    target->introduced = false;
    target->ended = false;
    return io != NULL &&
           alr_secure_open(&target->secure, io, &tls, streams, sizeof streams / sizeof streams[0], now);
}

/* After a login, an address can belong to another key than the one of an old connection. */
static bool same_target(const struct alr_target *target, const struct alr_address *address, const char *key)
{
    return target->address.port == address->port && strcmp(target->address.host, address->host) == 0 &&
           (key[0] == '\0' || target->key[0] == '\0' || strcmp(target->key, key) == 0);
}

static struct alr_target *join(const struct alr_address *address, const char *key, uint64_t now)
{
    struct alr_target *target = NULL;
    for (size_t i = 0; i < ALR_MAX_TARGETS; i++) {
        if (usable(&targets[i]) && same_target(&targets[i], address, key)) {
            targets[i].users++;
            return &targets[i];
        }
        if (!targets[i].used) {
            target = &targets[i];
        }
    }
    if (target == NULL || !connect(target, address, now)) {
        return NULL;
    }
    alr_update_reset(&target->update);
    target->used = true;
    target->address = *address;
    target->users = 1;
    target->unknown = false;
    return target;
}

struct alr_target *alr_target_join(const char *text, size_t size, uint64_t now, char key[ALR_KEY_TEXT_BYTES],
                                   const char **problem)
{
    struct alr_address address;
    struct alr_known_target known;
    *problem = alr_known_resolve(state_folder, text, size, &address, &known);
    if (*problem != NULL) {
        return NULL;
    }
    (void)snprintf(key, ALR_KEY_TEXT_BYTES, "%s", known.key); /* The two buffers have the same size. */
    return join(&address, key, now);
}

void alr_target_leave(struct alr_target *target)
{
    assert(target != NULL && target->used && target->users > 0);
    target->users--;
}

/* The Controller works only with a Target that it knows, and only if its address belongs to no other Target.
 * A known Target at a new address gets this address. */
static void check_key(struct alr_target *target, uint64_t now)
{
    struct alr_secure *secure = &target->secure;
    uint8_t id[ALR_TLS_KEY_ID_BYTES];
    char text[ALR_ADDRESS_TEXT_BYTES];
    struct alr_address address;
    if (!alr_tls_peer_id(&secure->tls, id)) {
        alr_secure_stop(secure, "The Target has no key that can be read.", now);
        return;
    }
    alr_key_text(id, target->key);
    alr_address_text(&target->address, text);
    const char *problem = alr_known_find(state_folder, text, strlen(text), &address, &target->owner);
    if (problem != NULL) {
        alr_secure_stop(secure, problem, now);
    } else if (target->owner.key[0] != '\0' && strcmp(target->owner.key, target->key) != 0) {
        target->different = true;
        alr_secure_stop(secure, "A different PC answers at this address.", now);
    } else if (!alr_trusted(state_folder, ALR_TRUSTED_TARGETS, id)) {
        target->unknown = true;
        alr_secure_stop(secure, "The Controller does not know the key of this Target.", now);
    } else if (!alr_known_seen(state_folder, target->key, &target->address, false)) {
        alr_secure_stop(secure, "The address of the Target cannot be saved in the state folder.", now);
    } else {
        alr_secure_admit(secure);
    }
}

bool alr_target_lost(const struct alr_target *target)
{
    return target->secure.phase == ALR_SECURE_CLOSED && !alr_update_reconnects(&target->update);
}

bool alr_target_ready(const struct alr_target *target)
{
    return target->secure.phase == ALR_SECURE_READY && !alr_update_holds(&target->update);
}

/* The Target ended the connection for its new version. The address does not answer until that version runs. */
static bool reconnect(struct alr_target *target, uint64_t now)
{
    if (target->unknown || target->different || target->secure.refused) {
        alr_update_stop_waiting(&target->update);
        return true;
    }
    return alr_update_try_now(&target->update, now) && connect(target, &target->address, now);
}

bool alr_target_forget(const struct alr_target *target)
{
    assert(target != NULL);
    uint8_t id[ALR_TLS_KEY_ID_BYTES];
    /* The access goes first. An address with no access does no harm. */
    return alr_tls_peer_id(&target->secure.tls, id) && alr_untrust(state_folder, ALR_TRUSTED_TARGETS, id) &&
           alr_known_forget(state_folder, target->key);
}

/* Gives the Target the name of this PC, so that a person can find it in the list of Controllers. It is the first
 * request on each connection, and its result is not important. An old Target Tool does not know it. */
static void introduce(struct alr_target *target)
{
    enum { OPERATION_BYTES = 2 };
    uint8_t content[OPERATION_BYTES + ALR_MAX_ADDRESS_BYTES];
    char *name = (char *)content + OPERATION_BYTES;
    target->introduced = true;
    alr_put_u16(content, ALR_OPERATION_INTRODUCE);
    if (!alr_platform_computer_name(name, ALR_MAX_ADDRESS_BYTES)) {
        return;
    }
    struct alr_stream *stream = alr_stream_open(&target->secure.link, content, OPERATION_BYTES + strlen(name));
    if (stream != NULL) {
        alr_stream_release(stream);
    }
}

/* The connection is over. */
static bool step_closed(struct alr_target *target, uint64_t now)
{
    if (target->secure.io == NULL) {
        return alr_update_reconnects(&target->update) && reconnect(target, now);
    }
    /* The last result and the end can come together. So the requests get one more turn. */
    if (target->ended) {
        alr_secure_close(&target->secure);
        alr_update_disconnected(&target->update);
    } else if (target->update.stream != NULL) {
        (void)alr_update_work(&target->update, &target->secure.link, now); /* This is a change in each case. */
    }
    target->ended = true;
    return true;
}

bool alr_targets_step(uint64_t now)
{
    bool moved = false;
    for (size_t i = 0; i < ALR_MAX_TARGETS; i++) {
        struct alr_target *target = &targets[i];
        if (!target->used) {
            continue;
        }
        moved = alr_secure_step(&target->secure, now) || moved;
        if (target->secure.phase == ALR_SECURE_CHECK_KEY) {
            check_key(target, now);
            moved = true;
        }
        if (target->secure.phase == ALR_SECURE_READY && !target->introduced) {
            introduce(target);
            moved = true;
        }
        if (target->secure.phase == ALR_SECURE_READY) {
            moved = alr_update_work(&target->update, &target->secure.link, now) || moved;
        } else if (target->secure.phase == ALR_SECURE_CLOSED) {
            moved = step_closed(target, now) || moved;
        }
        if (alr_target_lost(target) && target->secure.io == NULL && target->users == 0) {
            target->used = false;
        }
    }
    return moved;
}
