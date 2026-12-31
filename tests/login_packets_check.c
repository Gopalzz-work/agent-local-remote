/* Sends the longest login message over a real TLS connection and looks at the bytes that the other side decrypts.
 *   login_packets_check controller|target     the side that sends. Exit code 0: the message is not compressed
 * The text compresses very well, so a compressed message would be much shorter. */

#include <stdbool.h>
#include <stdint.h>
#include <stdlib.h>
#include <string.h>

#include "common/bytes.h"
#include "link/secure.h"
#include "platform/io.h"
#include "platform/platform.h"

enum { WAIT_MS = 10, MESSAGE_BYTES = ALR_LOGIN_HEADER_BYTES + ALR_MAX_LOGIN_BYTES };

/* The side that receives. It uses TLS with no code for packets or messages. */
struct receiver {
    struct alr_tls tls;
    struct alr_io *io;
    bool ready;
    size_t used;
    uint8_t plain[2 * MESSAGE_BYTES];
};

static struct alr_secure sender;
static struct alr_stream streams[1];
static struct receiver receiver;
static uint8_t message[ALR_MAX_LOGIN_BYTES];

/* False: the connection failed. */
static bool receive(void)
{
    static uint8_t bytes[ALR_IO_BUFFER_BYTES];
    size_t done = 0;
    if (alr_io_connected(receiver.io) == ALR_IO_WAIT) {
        return true;
    }
    if (alr_io_read(receiver.io, bytes, sizeof bytes, &done) == ALR_IO_CLOSED ||
        alr_tls_put(&receiver.tls, bytes, done) != done) {
        return false;
    }
    if (!receiver.ready) {
        const enum alr_tls_status status = alr_tls_handshake(&receiver.tls);
        receiver.ready = status == ALR_TLS_OK;
        if (status == ALR_TLS_FAILED) {
            return false;
        }
    } else if (receiver.used < sizeof receiver.plain) {
        if (alr_tls_read(&receiver.tls, receiver.plain + receiver.used, sizeof receiver.plain - receiver.used, &done) ==
            ALR_TLS_FAILED) {
            return false;
        }
        receiver.used += done;
    }
    const size_t size = alr_tls_take(&receiver.tls, bytes, sizeof bytes);
    return size == 0 || (alr_io_write(receiver.io, bytes, size, &done) == ALR_IO_OK && done == size);
}

static bool transfer(void)
{
    const uint64_t end = alr_platform_now_ms() + ALR_CONNECT_MS;
    bool sent = false;
    while (receiver.used < MESSAGE_BYTES && alr_platform_now_ms() < end) {
        const uint64_t now = alr_platform_now_ms();
        (void)alr_secure_step(&sender, now); /* The phase shows the state. */
        if (sender.phase == ALR_SECURE_CHECK_KEY) {
            alr_secure_login(&sender);
        }
        if (sender.phase == ALR_SECURE_LOGIN && !sent) {
            alr_secure_login_send(&sender, ALR_LOGIN_TEXT, message, sizeof message, now);
            sent = true;
        }
        if (sender.phase == ALR_SECURE_CLOSED || !receive()) {
            return false;
        }
        alr_io_wait(WAIT_MS);
    }
    return true;
}

/* The header and then exactly the text. */
static bool correct(void)
{
    return receiver.used == MESSAGE_BYTES && receiver.plain[0] == ALR_LOGIN_TEXT &&
           alr_get_u16(receiver.plain + 2) == sizeof message &&
           memcmp(receiver.plain + ALR_LOGIN_HEADER_BYTES, message, sizeof message) == 0;
}

static bool check(bool controller_sends)
{
    struct alr_tls_identity identity;
    struct alr_tls_context controller;
    struct alr_tls_context target;
    struct alr_io *accepted = NULL;
    uint16_t port = 0;
    if (!alr_io_start_small() || !alr_tls_identity_create(&identity) ||
        !alr_tls_context_open(&controller, ALR_TLS_CONTROLLER, &identity) ||
        !alr_tls_context_open(&target, ALR_TLS_TARGET, &identity) || !alr_tls_context_login(&controller)) {
        return false;
    }
    struct alr_io *listener = alr_io_listen_tcp("127.0.0.1", 0, &port);
    struct alr_io *connected = listener == NULL ? NULL : alr_io_connect_tcp("127.0.0.1", port);
    const uint64_t end = alr_platform_now_ms() + ALR_CONNECT_MS;
    while (connected != NULL && accepted == NULL && alr_platform_now_ms() < end) {
        alr_io_wait(WAIT_MS);
        accepted = alr_io_accept(listener);
    }
    if (accepted == NULL) {
        return false;
    }
    receiver.io = controller_sends ? accepted : connected;
    return alr_tls_open(&receiver.tls, controller_sends ? &target : &controller) &&
           alr_secure_open(&sender, controller_sends ? connected : accepted, controller_sends ? &controller : &target,
                           streams, 1, alr_platform_now_ms()) &&
           transfer() && correct();
}

int main(int argc, char *argv[])
{
    struct alr_arguments arguments;
    if (!alr_platform_start(argc, argv, &arguments) || arguments.count != 2) {
        return EXIT_FAILURE;
    }
    for (size_t i = 0; i < sizeof message; i++) {
        message[i] = 'a';
    }
    return check(strcmp(arguments.values[1], "controller") == 0) ? EXIT_SUCCESS : EXIT_FAILURE;
}
