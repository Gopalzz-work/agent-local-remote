/* A Target that does not know the Tools Password, but says that each login is correct.
 *   false_target <state folder> <iterations>
 * It prints its port, and then each login message that it gets. The test stops the process. */

#include <stdbool.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "access/identity.h"
#include "common/program.h"
#include "link/secure.h"
#include "platform/io.h"

enum { FIRST_BYTES = 24 }; /* "p=tls-exporter,,n=alr,r=" */

static struct alr_secure secure;
static struct alr_stream streams[1];

static bool print_line(const char *text)
{
    return printf("%s\n", text) > 0 && fflush(stdout) == 0;
}

static void on_message(const char *in, const char *iterations, uint64_t now)
{
    char out[ALR_MAX_LOGIN_BYTES];
    int length = 0;
    if (!print_line(in)) {
        return;
    }
    if (strncmp(in, "p=", 2) == 0 && strlen(in) > FIRST_BYTES) {
        length = snprintf(out, sizeof out, "r=%sFalseTargetFalseTargetFalseTarge,s=W22ZaJ0SNY7soEsUEjb6gQ==,i=%s",
                          in + FIRST_BYTES, iterations);
    } else {
        length = snprintf(out, sizeof out, "v=6rriTRBi23WpRR/wtup+mMhUZUn/dB5nLTJRsjl95G4=");
    }
    if (length > 0) {
        alr_secure_login_send(&secure, ALR_LOGIN_TEXT, out, (size_t)length, now);
    }
}

static void serve_one(struct alr_io *io, const struct alr_tls_context *tls, const char *iterations)
{
    if (!alr_secure_open(&secure, io, tls, streams, 1, alr_platform_now_ms())) {
        return;
    }
    while (secure.phase != ALR_SECURE_CLOSED) {
        const uint64_t now = alr_platform_now_ms();
        const bool moved = alr_secure_step(&secure, now);
        char in[ALR_MAX_LOGIN_BYTES + 1];
        uint8_t kind = 0;
        size_t size = 0;
        if (secure.phase == ALR_SECURE_CHECK_KEY && alr_tls_is_login(&secure.tls)) {
            alr_secure_login(&secure);
        } else if (secure.phase == ALR_SECURE_CHECK_KEY) {
            alr_secure_refuse(&secure, "This is not a login.", now);
        } else if (secure.phase == ALR_SECURE_LOGIN && alr_secure_login_take(&secure, &kind, in, &size)) {
            in[size] = '\0';
            on_message(in, iterations, now);
        }
        alr_io_wait(moved ? 0 : ALR_LOOP_MS);
    }
    alr_secure_close(&secure);
}

int main(int argc, char *argv[])
{
    struct alr_arguments arguments;
    struct alr_tls_identity identity;
    struct alr_tls_context tls;
    uint16_t port = 0;
    if (!alr_platform_start(argc, argv, &arguments) || arguments.count != 3 || !alr_io_start() ||
        !alr_identity_open(arguments.values[1], &identity) ||
        !alr_tls_context_open(&tls, ALR_TLS_TARGET, &identity)) {
        return EXIT_FAILURE;
    }
    struct alr_io *listener = alr_io_listen_tcp("127.0.0.1", 0, &port);
    if (listener == NULL || printf("%u\n", (unsigned int)port) < 0 || fflush(stdout) != 0) {
        return EXIT_FAILURE;
    }
    for (;;) {
        struct alr_io *io = alr_io_accept(listener);
        if (io != NULL) {
            serve_one(io, &tls, arguments.values[2]);
        } else {
            alr_io_wait(ALR_LOOP_MS);
        }
    }
}
