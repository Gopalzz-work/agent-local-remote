#ifndef ALR_LINK_SECURE_H
#define ALR_LINK_SECURE_H

/* A connection between the Broker and a Target Tool: packets in TLS on a TCP stream.
 *
 * The caller calls alr_secure_step again and again. In the phase CHECK_KEY the caller must compare the
 * key of the other side with its list and call alr_secure_admit or alr_secure_stop. No packet is read
 * before that.
 *
 * A login is another kind of connection. The Controller selects it with alr_tls_context_login. In the
 * phase CHECK_KEY, both sides call alr_secure_login. Then they exchange login messages, never packets, and
 * the connection ends. A login message has a header of 4 bytes: kind (1), zero (1), size (2). */

#include <stdbool.h>
#include <stdint.h>

#include "link/link.h"
#include "platform/io.h"
#include "tls/tls.h"

enum alr_secure_phase {
    ALR_SECURE_CLOSED, /* The caller must call alr_secure_close. */
    ALR_SECURE_CONNECT,
    ALR_SECURE_HANDSHAKE,
    ALR_SECURE_CHECK_KEY,
    ALR_SECURE_LOGIN,
    ALR_SECURE_HELLO,
    ALR_SECURE_READY,
    ALR_SECURE_STOPPING /* The last bytes go out. Received bytes have no effect. */
};

enum { ALR_LOGIN_HEADER_BYTES = 4 };

enum alr_login_kind {
    /* A text of SCRAM. */
    ALR_LOGIN_TEXT = 1,
    /* From the Target: enum alr_login_refusal (1), zero (3), seconds to wait (4). */
    ALR_LOGIN_REFUSED = 2
};

struct alr_secure {
    enum alr_secure_phase phase;
    struct alr_io *io;
    struct alr_tls tls;
    struct alr_link link;
    const char *reason; /* The first problem, or NULL. */
    bool refused;       /* The other side does not know the key of this side. */
    bool asked;         /* A sign of life must come before <deadline>. */
    bool output_ended;
    bool no_compression;
    uint64_t deadline;
    uint64_t last_received;
    size_t in_start;
    size_t in_end;
    size_t out_start;
    size_t out_end;
    uint8_t in[ALR_IO_BUFFER_BYTES];
    uint8_t out[ALR_IO_BUFFER_BYTES];
    size_t login_used;
    uint8_t login_in[ALR_LOGIN_HEADER_BYTES + ALR_MAX_LOGIN_BYTES];
};

/* Takes the stream in each case. The Controller opens requests, and the Target accepts them. */
bool alr_secure_open(struct alr_secure *secure, struct alr_io *io, const struct alr_tls_context *context,
                     struct alr_stream *pool, size_t pool_size, uint64_t now);
/* Returns true if something moved or changed. */
bool alr_secure_step(struct alr_secure *secure, uint64_t now);
/* This side knows the key of the other side. Compression is on, except after alr_secure_no_compression. */
void alr_secure_admit(struct alr_secure *secure);
/* Turns compression off in both directions. Call it before alr_secure_admit. */
void alr_secure_no_compression(struct alr_secure *secure);
/* This side does not know the key. It tells this to the other side and stops. */
void alr_secure_refuse(struct alr_secure *secure, const char *reason, uint64_t now);
/* Starts the exchange of login messages. alr_tls_is_login must be true. */
void alr_secure_login(struct alr_secure *secure);
void alr_secure_login_send(struct alr_secure *secure, enum alr_login_kind kind, const void *data,
                           size_t size, uint64_t now);
/* Takes one received message. <data> must have ALR_MAX_LOGIN_BYTES. Returns false if there is none. A last
 * message can be here after the connection closed. */
bool alr_secure_login_take(struct alr_secure *secure, uint8_t *kind, void *data, size_t *size);
/* Sends the bytes that wait and stops. <reason> must be a constant text. */
void alr_secure_stop(struct alr_secure *secure, const char *reason, uint64_t now);
/* Works in each phase. */
void alr_secure_close(struct alr_secure *secure);

#endif
