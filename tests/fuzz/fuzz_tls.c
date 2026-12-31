/* The first bytes of a connection, with the real TLS: before a key is known. The other side is a correct TLS side whose
 * bytes the input can change. The first byte has the options. Then commands follow, as in world.h. */

#include <stdio.h>
#include <stdlib.h>

#include "common/bytes.h"
#include "link/secure.h"
#include "network.h"

enum { CONTROLLER = 1, LOGIN = 2, KNOWN = 4, KINDS_MASK = 3, HEADER_BYTES = 4, CHANGE_BYTES = 3, STREAMS = 4, TURNS = 20000 };
enum kind { MOVE /* Pairs of position (2) and value (1). */, BYTES, PLAIN, TIME };

int LLVMFuzzerInitialize(const int *argc, char ***argv);
int LLVMFuzzerTestOneInput(const uint8_t *data, size_t size);

static struct alr_tls_context contexts[2];
static struct alr_tls_context login_context;
static struct alr_secure secure;
static struct alr_stream streams[STREAMS];
static struct alr_tls other;
static uint64_t now_ms;

/* Only the event loop of a program uses it. */
void fuzz_idle(uint32_t time_ms)
{
    (void)time_ms;
}

static void require(bool correct, const char *text)
{
    if (!correct) {
        (void)fprintf(stderr, "fuzz_tls: %s\n", text);
        abort();
    }
}

int LLVMFuzzerInitialize(const int *argc, char ***argv)
{
    struct alr_tls_identity identity;
    (void)argc;
    (void)argv;
    require(alr_tls_identity_create(&identity) && alr_tls_context_open(&contexts[0], ALR_TLS_TARGET, &identity) &&
                alr_tls_context_open(&contexts[1], ALR_TLS_CONTROLLER, &identity) &&
                alr_tls_context_open(&login_context, ALR_TLS_CONTROLLER, &identity) &&
                alr_tls_context_login(&login_context),
            "TLS cannot start.");
    alr_tls_identity_free(&identity);
    return 0;
}

static void check_key(uint32_t options)
{
    if (alr_tls_is_login(&secure.tls)) {
        alr_secure_login(&secure);
    } else if ((options & KNOWN) != 0) {
        alr_secure_admit(&secure);
    } else {
        alr_secure_refuse(&secure, "The key is not known.", now_ms);
    }
}

/* The program does all that it can do. */
static void work(uint32_t options)
{
    uint8_t message[ALR_MAX_LOGIN_BYTES];
    uint8_t kind = 0;
    size_t size = 0;
    int turns = 0;
    while (alr_secure_step(&secure, now_ms) && secure.phase != ALR_SECURE_CLOSED) {
        turns++; /* Each login message needs one, and the smallest message has 4 bytes. */
        require(turns < TURNS, "The connection never waits.");
        if (alr_secure_login_take(&secure, &kind, message, &size)) {
            require(size <= sizeof message, "A login message is too long.");
        }
    }
    if (secure.phase == ALR_SECURE_CHECK_KEY) {
        check_key(options);
        (void)alr_secure_step(&secure, now_ms); /* The next command continues. */
    }
    (void)alr_secure_login_take(&secure, &kind, message, &size); /* It can be here after the end. */
}

/* From the other side to the program, with changes. */
static void move(struct alr_io *io, const uint8_t *changes, size_t size)
{
    static uint8_t bytes[ALR_TLS_BUFFER_BYTES];
    (void)alr_tls_put(&other, io->reply, io->reply_size); /* What does not fit is lost. */
    io->reply_size = 0;
    (void)alr_tls_handshake(&other); /* Its state is in the bytes below. */
    const size_t count = alr_tls_take(&other, bytes, sizeof bytes);
    for (size_t i = 0; count > 0 && i + CHANGE_BYTES <= size; i += CHANGE_BYTES) {
        const size_t place = alr_get_u16(changes + i) % count;
        const uint32_t value = (uint32_t)bytes[place] ^ (uint32_t)changes[i + 2];
        bytes[place] = (uint8_t)value;
    }
    fuzz_give(io, bytes, count);
}

static void run_command(struct alr_io *io, const uint8_t *at, size_t size)
{
    size_t done = 0;
    switch (at[0] & KINDS_MASK) {
    case MOVE:
        move(io, at + HEADER_BYTES, size);
        break;
    case BYTES:
        fuzz_give(io, at + HEADER_BYTES, size);
        break;
    case PLAIN:
        if (size > 0) {
            (void)alr_tls_write(&other, at + HEADER_BYTES, size, &done); /* Before the handshake, it has no effect. */
        }
        move(io, NULL, 0);
        break;
    default:
        now_ms += (uint64_t)at[1] * 100;
        break;
    }
}

int LLVMFuzzerTestOneInput(const uint8_t *data, size_t size)
{
    if (size == 0) {
        return 0;
    }
    const uint32_t options = data[0];
    const bool controller = (options & CONTROLLER) != 0;
    const struct alr_tls_context *context = controller && (options & LOGIN) != 0 ? &login_context : &contexts[controller];
    const struct alr_tls_context *peer = controller ? &contexts[0] : (options & LOGIN) != 0 ? &login_context : &contexts[1];
    struct alr_io *io = fuzz_connect(FUZZ_OUTGOING);
    require(io != NULL && alr_tls_open(&other, peer) &&
                alr_secure_open(&secure, io, context, streams, STREAMS, now_ms),
            "The connection cannot start.");
    size_t at = 1;
    work(options);
    while (size - at >= HEADER_BYTES && secure.phase != ALR_SECURE_CLOSED) {
        const size_t wanted = alr_get_u16(data + at + 2);
        const size_t left = size - at - HEADER_BYTES;
        const size_t part = wanted < left ? wanted : left;
        run_command(io, data + at, part);
        at += HEADER_BYTES + part;
        work(options);
    }
    alr_secure_close(&secure);
    alr_tls_close(&other);
    return 0;
}
