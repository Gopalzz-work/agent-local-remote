/* Takes the place of tls/tls.c: the same buffers, but no encryption. So the fuzzer sees the bytes that a program
 * reads after the decryption, and a run is fast. fuzz_tls.c uses the real one.
 *
 * The first byte of a connection is its handshake. See network.h. */

#include <openssl/crypto.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "common/bytes.h"
#include "link/packet.h"
#include "network.h"
#include "tls/tls.h"

enum { SESSIONS = 64, HELLO_FIXED_BYTES = 4 };

struct buffer {
    size_t used;
    uint8_t data[ALR_TLS_BUFFER_BYTES];
};

struct session {
    bool used;
    bool ready;
    enum alr_tls_role role;
    uint8_t handshake;
    size_t written;
    struct buffer in;
    struct buffer out;
};

static struct session sessions[SESSIONS];
bool fuzz_key_has_access[FUZZ_KEY_MASK + 1];

void fuzz_key(uint8_t number, uint8_t *id)
{
    (void)memset(id, 0xA0 + number, ALR_TLS_KEY_ID_BYTES); /* It returns its first argument. */
}

static struct session *session_of(const struct alr_tls *tls)
{
    return (struct session *)(void *)tls->session;
}

static size_t take(struct buffer *buffer, uint8_t *data, size_t size)
{
    const size_t part = size < buffer->used ? size : buffer->used;
    alr_copy(data, buffer->data, part);
    alr_move(buffer->data, buffer->data + part, buffer->used - part);
    buffer->used -= part;
    return part;
}

static size_t put(struct buffer *buffer, const uint8_t *data, size_t size)
{
    const size_t space = sizeof buffer->data - buffer->used;
    const size_t part = size < space ? size : space;
    alr_copy(buffer->data + buffer->used, data, part);
    buffer->used += part;
    return part;
}

/* A side with a key that is not known gets one HELLO with "no access" from the Target, and nothing from the Broker. */
static void check_access(const struct session *session, const uint8_t *data, size_t size)
{
    const size_t largest = ALR_PACKET_HEADER_BYTES + HELLO_FIXED_BYTES + ALR_MAX_VERSION_BYTES;
    if (fuzz_key_has_access[session->handshake & FUZZ_KEY_MASK] || (session->handshake & FUZZ_LOGIN) != 0) {
        return;
    }
    if (session->role == ALR_TLS_CONTROLLER || session->written + size > largest ||
        (session->written == 0 && size > ALR_PACKET_HEADER_BYTES && data[ALR_PACKET_HEADER_BYTES] != 0)) {
        (void)fprintf(stderr, "A side with an unknown key got an answer.\n");
        abort();
    }
}

bool alr_tls_identity_create(struct alr_tls_identity *identity)
{
    static uint8_t mark;
    identity->key = (EVP_PKEY *)(void *)&mark;
    identity->certificate = NULL;
    return true;
}

void alr_tls_identity_free(struct alr_tls_identity *identity)
{
    identity->key = NULL;
}

size_t alr_tls_identity_save(const struct alr_tls_identity *identity, uint8_t *pem, size_t size)
{
    (void)identity;
    pem[0] = 'k';
    return size > 0 ? 1 : 0;
}

bool alr_tls_identity_load(struct alr_tls_identity *identity, const uint8_t *pem, size_t size)
{
    (void)pem;
    return size > 0 && alr_tls_identity_create(identity);
}

void alr_tls_clear(void *data, size_t size)
{
    OPENSSL_cleanse(data, size);
}

bool alr_tls_identity_id(const struct alr_tls_identity *identity, uint8_t id[ALR_TLS_KEY_ID_BYTES])
{
    (void)identity;
    fuzz_key(FUZZ_KEY_MASK + 1, id);
    return true;
}

bool alr_tls_context_open(struct alr_tls_context *context, enum alr_tls_role role,
                          const struct alr_tls_identity *identity)
{
    (void)identity;
    context->role = role;
    context->settings = NULL;
    return true;
}

void alr_tls_context_close(struct alr_tls_context *context)
{
    context->settings = NULL;
}

bool alr_tls_context_login(struct alr_tls_context *context)
{
    (void)context;
    return true;
}

bool alr_tls_open(struct alr_tls *tls, const struct alr_tls_context *context)
{
    for (size_t i = 0; i < SESSIONS; i++) {
        struct session *session = &sessions[i];
        if (!session->used) {
            session->used = true;
            session->ready = false;
            session->role = context->role;
            session->handshake = 0;
            session->written = 0;
            session->in.used = 0;
            session->out.used = 0;
            tls->session = (SSL *)(void *)session;
            tls->network = NULL;
            tls->failed = false;
            return true;
        }
    }
    return false;
}

void alr_tls_close(struct alr_tls *tls)
{
    if (tls->session != NULL) {
        session_of(tls)->used = false;
        tls->session = NULL;
    }
}

enum alr_tls_status alr_tls_handshake(struct alr_tls *tls)
{
    struct session *session = session_of(tls);
    if (tls->failed) {
        return ALR_TLS_FAILED;
    }
    if (take(&session->in, &session->handshake, 1) == 0) {
        return ALR_TLS_WAIT;
    }
    session->ready = true;
    tls->failed = (session->handshake & FUZZ_BROKEN) != 0;
    return tls->failed ? ALR_TLS_FAILED : ALR_TLS_OK;
}

bool alr_tls_peer_id(const struct alr_tls *tls, uint8_t id[ALR_TLS_KEY_ID_BYTES])
{
    fuzz_key(session_of(tls)->handshake & FUZZ_KEY_MASK, id);
    return session_of(tls)->ready;
}

bool alr_tls_is_login(const struct alr_tls *tls)
{
    return (session_of(tls)->handshake & FUZZ_LOGIN) != 0;
}

bool alr_tls_binding(const struct alr_tls *tls, uint8_t binding[ALR_TLS_BINDING_BYTES])
{
    (void)memset(binding, 'b', ALR_TLS_BINDING_BYTES); /* It returns its first argument. */
    return session_of(tls)->ready;
}

enum alr_tls_status alr_tls_read(struct alr_tls *tls, uint8_t *data, size_t size, size_t *done)
{
    *done = 0;
    if (tls->failed) {
        return ALR_TLS_FAILED;
    }
    *done = take(&session_of(tls)->in, data, size);
    return *done > 0 ? ALR_TLS_OK : ALR_TLS_WAIT;
}

enum alr_tls_status alr_tls_write(struct alr_tls *tls, const uint8_t *data, size_t size, size_t *done)
{
    struct session *session = session_of(tls);
    *done = 0;
    if (tls->failed) {
        return ALR_TLS_FAILED;
    }
    check_access(session, data, size);
    *done = put(&session->out, data, size);
    session->written += *done;
    return *done > 0 ? ALR_TLS_OK : ALR_TLS_WAIT;
}

size_t alr_tls_put(struct alr_tls *tls, const uint8_t *data, size_t size)
{
    return tls->session == NULL ? 0 : put(&session_of(tls)->in, data, size);
}

size_t alr_tls_take(struct alr_tls *tls, uint8_t *data, size_t size)
{
    return tls->session == NULL ? 0 : take(&session_of(tls)->out, data, size);
}
