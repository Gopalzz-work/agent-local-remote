#include "link/secure.h"

#include <assert.h>
#include <string.h>

#include "common/bytes.h"

/* The blocks that one connection moves before the other connections get their turn. */
enum { TURN_BLOCKS = 4 };

bool alr_secure_open(struct alr_secure *secure, struct alr_io *io, const struct alr_tls_context *context,
                     struct alr_stream *pool, size_t pool_size, uint64_t now)
{
    assert(secure != NULL && io != NULL && context != NULL);
    if (!alr_tls_open(&secure->tls, context)) {
        alr_io_close(io);
        return false;
    }
    secure->phase = ALR_SECURE_CONNECT;
    secure->io = io;
    secure->reason = NULL;
    secure->refused = false;
    secure->asked = false;
    secure->output_ended = false;
    secure->no_compression = false;
    secure->deadline = now + (context->role == ALR_TLS_TARGET ? ALR_GUEST_MS : ALR_CONNECT_MS);
    secure->last_received = now;
    secure->in_start = 0;
    secure->in_end = 0;
    secure->out_start = 0;
    secure->out_end = 0;
    secure->login_used = 0;
    alr_link_open(&secure->link, context->role == ALR_TLS_CONTROLLER, pool, pool_size);
    return true;
}

void alr_secure_stop(struct alr_secure *secure, const char *reason, uint64_t now)
{
    assert(secure != NULL && reason != NULL);
    if (secure->phase == ALR_SECURE_STOPPING || secure->phase == ALR_SECURE_CLOSED) {
        return;
    }
    secure->reason = reason;
    secure->deadline = now + ALR_CLOSE_MS;
    secure->phase = secure->phase == ALR_SECURE_CONNECT ? ALR_SECURE_CLOSED : ALR_SECURE_STOPPING;
}

void alr_secure_admit(struct alr_secure *secure)
{
    assert(secure != NULL && secure->phase == ALR_SECURE_CHECK_KEY);
    if (!secure->no_compression) {
        alr_link_allow_compression(&secure->link);
    }
    alr_link_hello(&secure->link, true);
    secure->phase = ALR_SECURE_HELLO;
}

void alr_secure_no_compression(struct alr_secure *secure)
{
    assert(secure != NULL && secure->phase == ALR_SECURE_CHECK_KEY);
    secure->no_compression = true;
}

void alr_secure_refuse(struct alr_secure *secure, const char *reason, uint64_t now)
{
    assert(secure != NULL && secure->phase == ALR_SECURE_CHECK_KEY);
    alr_link_hello(&secure->link, false);
    alr_secure_stop(secure, reason, now);
}

void alr_secure_login(struct alr_secure *secure)
{
    assert(secure != NULL && secure->phase == ALR_SECURE_CHECK_KEY && alr_tls_is_login(&secure->tls));
    secure->phase = ALR_SECURE_LOGIN;
}

void alr_secure_login_send(struct alr_secure *secure, enum alr_login_kind kind, const void *data,
                           size_t size, uint64_t now)
{
    assert(secure != NULL && secure->phase == ALR_SECURE_LOGIN && data != NULL);
    assert(size <= ALR_MAX_LOGIN_BYTES);
    uint8_t message[ALR_LOGIN_HEADER_BYTES + ALR_MAX_LOGIN_BYTES] = {(uint8_t)kind};
    size_t done = 0;
    alr_put_u16(message + 2, (uint16_t)size);
    alr_copy(message + ALR_LOGIN_HEADER_BYTES, data, size);
    /* Each side waits for an answer to its message, so the TLS buffer always has space. */
    if (alr_tls_write(&secure->tls, message, ALR_LOGIN_HEADER_BYTES + size, &done) != ALR_TLS_OK ||
        done != ALR_LOGIN_HEADER_BYTES + size) {
        alr_secure_stop(secure, "The login message was not sent.", now);
    }
}

/* The size of the message that comes in, or of its header until the header is here. */
static size_t login_size(const struct alr_secure *secure)
{
    return secure->login_used < ALR_LOGIN_HEADER_BYTES
               ? ALR_LOGIN_HEADER_BYTES
               : ALR_LOGIN_HEADER_BYTES + (size_t)alr_get_u16(secure->login_in + 2);
}

bool alr_secure_login_take(struct alr_secure *secure, uint8_t *kind, void *data, size_t *size)
{
    assert(secure != NULL && kind != NULL && data != NULL && size != NULL);
    if (secure->login_used < ALR_LOGIN_HEADER_BYTES || secure->login_used < login_size(secure)) {
        return false;
    }
    *kind = secure->login_in[0];
    *size = secure->login_used - ALR_LOGIN_HEADER_BYTES;
    alr_copy(data, secure->login_in + ALR_LOGIN_HEADER_BYTES, *size);
    secure->login_used = 0;
    return true;
}

static bool receive_login(struct alr_secure *secure, uint64_t now)
{
    size_t done = 0;
    const size_t size = login_size(secure);
    if (size > sizeof secure->login_in) {
        alr_secure_stop(secure, "A login message is too long.", now);
        return true;
    }
    if (secure->login_used == size) {
        return false; /* The caller must take the message first. */
    }
    if (alr_tls_read(&secure->tls, secure->login_in + secure->login_used, size - secure->login_used,
                     &done) == ALR_TLS_FAILED) {
        alr_secure_stop(secure, "The other side closed the connection.", now);
        return true;
    }
    secure->login_used += done;
    return done > 0;
}

static void lose(struct alr_secure *secure, const char *reason)
{
    if (secure->reason == NULL) {
        secure->reason = reason;
    }
    secure->phase = ALR_SECURE_CLOSED;
}

/* Encrypted bytes from TLS to the network. */
static bool move_out(struct alr_secure *secure)
{
    if (secure->out_start == secure->out_end) {
        secure->out_start = 0;
        secure->out_end = alr_tls_take(&secure->tls, secure->out, sizeof secure->out);
    }
    if (secure->out_start == secure->out_end) {
        return false;
    }
    size_t done = 0;
    const enum alr_io_status status =
        alr_io_write(secure->io, secure->out + secure->out_start, secure->out_end - secure->out_start, &done);
    if (status == ALR_IO_CLOSED) {
        lose(secure, alr_io_reason(secure->io));
    }
    secure->out_start += done;
    return done > 0;
}

/* Encrypted bytes from the network to TLS. */
static bool move_in(struct alr_secure *secure, uint64_t now, bool *ended)
{
    if (secure->in_start == secure->in_end) {
        size_t done = 0;
        secure->in_start = 0;
        *ended = alr_io_read(secure->io, secure->in, sizeof secure->in, &done) == ALR_IO_CLOSED;
        secure->in_end = done;
        if (done > 0) {
            secure->last_received = now;
            if (secure->phase == ALR_SECURE_READY) {
                secure->asked = false;
            }
        }
    }
    const size_t done =
        alr_tls_put(&secure->tls, secure->in + secure->in_start, secure->in_end - secure->in_start);
    secure->in_start += done;
    return done > 0;
}

/* Packets from the link to TLS. */
static bool send_packets(struct alr_secure *secure)
{
    size_t size = 0;
    size_t done = 0;
    const uint8_t *bytes = alr_link_output(&secure->link, &size);
    if (size == 0) {
        return false;
    }
    (void)alr_tls_write(&secure->tls, bytes, size, &done); /* The next read finds a failed connection. */
    alr_link_sent(&secure->link, done);
    return done > 0;
}

/* Packets from TLS to the link. */
static bool receive_packets(struct alr_secure *secure, uint64_t now)
{
    size_t space = 0;
    size_t done = 0;
    uint8_t *bytes = alr_link_space(&secure->link, &space);
    if (space > 0) {
        if (alr_tls_read(&secure->tls, bytes, space, &done) == ALR_TLS_FAILED) {
            alr_secure_stop(secure, "The other side closed the connection.", now);
            return true;
        }
        alr_link_received(&secure->link, done);
    }
    if (secure->link.error != NULL) {
        alr_secure_stop(secure, secure->link.error, now);
        return true;
    }
    return done > 0;
}

static bool exchange(struct alr_secure *secure, uint64_t now)
{
    const bool received = receive_packets(secure, now);
    if (secure->phase == ALR_SECURE_HELLO && secure->link.hello_received) {
        if (secure->link.admitted) {
            secure->phase = ALR_SECURE_READY;
        } else {
            secure->refused = true;
            alr_secure_stop(secure, "The other side does not know the key of this PC.", now);
        }
        return true;
    }
    return send_packets(secure) || received;
}

static bool handshake(struct alr_secure *secure, uint64_t now)
{
    switch (alr_tls_handshake(&secure->tls)) {
    case ALR_TLS_OK:
        secure->phase = ALR_SECURE_CHECK_KEY;
        return true;
    case ALR_TLS_WAIT:
        return false;
    default:
        alr_secure_stop(secure, "The secure connection failed. The other side is possibly not alr.", now);
        return true;
    }
}

/* One pass while the connection works. */
static bool work(struct alr_secure *secure, uint64_t now)
{
    bool ended = false;
    bool moved = move_in(secure, now, &ended);
    if (secure->phase == ALR_SECURE_HANDSHAKE) {
        moved = handshake(secure, now) || moved;
    } else if (secure->phase == ALR_SECURE_LOGIN) {
        moved = receive_login(secure, now) || moved;
    } else if (secure->phase == ALR_SECURE_HELLO || secure->phase == ALR_SECURE_READY) {
        moved = exchange(secure, now) || moved;
    }
    moved = (secure->phase != ALR_SECURE_CLOSED && move_out(secure)) || moved;
    if (ended && !moved && secure->phase != ALR_SECURE_CLOSED) {
        lose(secure, alr_io_reason(secure->io));
        return true;
    }
    return moved;
}

/* The other side can still send. An early close would destroy the last bytes of this side, so this
 * side reads until the other side closes too. */
static bool stop_step(struct alr_secure *secure, uint64_t now)
{
    bool moved = send_packets(secure);
    moved = move_out(secure) || moved;
    size_t done = 0;
    if (secure->phase == ALR_SECURE_STOPPING &&
        alr_io_read(secure->io, secure->in, sizeof secure->in, &done) == ALR_IO_CLOSED) {
        lose(secure, secure->reason);
        return true;
    }
    if (!moved && !secure->output_ended && alr_io_flush(secure->io) == ALR_IO_OK) {
        alr_io_end(secure->io);
        secure->output_ended = true;
    }
    if (now >= secure->deadline) {
        lose(secure, secure->reason);
    }
    return moved || done > 0 || secure->phase == ALR_SECURE_CLOSED;
}

/* Finds a side that does not answer. */
static void check_time(struct alr_secure *secure, uint64_t now)
{
    if (secure->phase != ALR_SECURE_READY) {
        if (now >= secure->deadline) {
            lose(secure, "No answer came in time.");
        }
        return;
    }
    if (secure->asked) {
        if (now >= secure->deadline) {
            lose(secure, "The other side does not answer.");
        }
        return;
    }
    if (now >= secure->last_received + ALR_QUIET_MS) {
        alr_link_ping(&secure->link);
        secure->asked = true;
        secure->deadline = now + ALR_ANSWER_MS;
    }
}

bool alr_secure_step(struct alr_secure *secure, uint64_t now)
{
    assert(secure != NULL);
    if (secure->phase == ALR_SECURE_CLOSED || secure->phase == ALR_SECURE_CHECK_KEY) {
        return false;
    }
    if (secure->phase == ALR_SECURE_STOPPING) {
        return stop_step(secure, now);
    }
    if (secure->phase == ALR_SECURE_CONNECT) {
        const enum alr_io_status status = alr_io_connected(secure->io);
        if (status == ALR_IO_CLOSED) {
            lose(secure, alr_io_reason(secure->io));
            return true;
        }
        if (status == ALR_IO_WAIT) {
            check_time(secure, now);
            return secure->phase == ALR_SECURE_CLOSED;
        }
        secure->phase = ALR_SECURE_HANDSHAKE;
    }
    bool moved = false;
    bool more = true;
    for (int i = 0; more && i < TURN_BLOCKS && secure->phase != ALR_SECURE_CLOSED &&
                    secure->phase != ALR_SECURE_STOPPING && secure->phase != ALR_SECURE_CHECK_KEY;
         i++) {
        more = work(secure, now);
        moved = moved || more;
    }
    if (!moved && secure->phase != ALR_SECURE_CLOSED) {
        check_time(secure, now);
        moved = secure->phase == ALR_SECURE_CLOSED;
    }
    return moved;
}

void alr_secure_close(struct alr_secure *secure)
{
    assert(secure != NULL && secure->io != NULL);
    alr_link_close(&secure->link);
    alr_tls_close(&secure->tls);
    alr_io_close(secure->io);
    secure->io = NULL;
    secure->phase = ALR_SECURE_CLOSED;
}
