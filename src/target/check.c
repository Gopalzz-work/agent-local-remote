#include "target/check.h"

#include <assert.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "access/identity.h"
#include "common/limits.h"
#include "common/program.h"
#include "link/secure.h"
#include "platform/io.h"

static struct alr_secure secure;
static struct alr_stream unused_streams[1]; /* No request is sent, but the connection needs a pool. */

/* Returns NULL, or the problem. */
static const char *connect_once(const struct alr_tls_context *tls, const uint8_t id[ALR_TLS_KEY_ID_BYTES],
                                const char *address, uint16_t port)
{
    uint8_t peer[ALR_TLS_KEY_ID_BYTES];
    struct alr_io *io = alr_io_connect_tcp(address, port);
    if (io == NULL || !alr_secure_open(&secure, io, tls, unused_streams, 1, alr_platform_now_ms())) {
        return "The connection cannot start.";
    }
    /* The connection has a time limit, so this loop ends. */
    while (secure.phase != ALR_SECURE_CHECK_KEY && secure.phase != ALR_SECURE_CLOSED) {
        const bool moved = alr_secure_step(&secure, alr_platform_now_ms());
        alr_io_wait(moved ? 0 : ALR_LOOP_MS);
    }
    const char *problem = NULL;
    if (secure.phase == ALR_SECURE_CLOSED) {
        problem = secure.reason == NULL ? "The connection was lost." : secure.reason;
    } else if (!alr_tls_peer_id(&secure.tls, peer) || memcmp(peer, id, sizeof peer) != 0) {
        problem = "Another program or another Target Tool uses the port.";
    }
    alr_secure_close(&secure);
    return problem;
}

const char *alr_check_answer(const struct alr_server_options *options)
{
    assert(options != NULL && options->folder != NULL);
    struct alr_tls_identity identity;
    struct alr_tls_context tls;
    uint8_t id[ALR_TLS_KEY_ID_BYTES];
    if (!alr_identity_open(options->folder, &identity)) {
        return "The key file in the state folder cannot be used.";
    }
    const bool ready = alr_tls_identity_id(&identity, id) && alr_io_start() &&
                       alr_tls_context_open(&tls, ALR_TLS_CONTROLLER, &identity);
    alr_tls_identity_free(&identity);
    if (!ready) {
        return "The test cannot start its network functions.";
    }
    /* 0.0.0.0 means all addresses of this PC. */
    const bool all = strcmp(options->address, "0.0.0.0") == 0;
    const char *problem = connect_once(&tls, id, all ? "127.0.0.1" : options->address, options->port);
    alr_tls_context_close(&tls);
    alr_io_stop();
    return problem;
}

int alr_check(const struct alr_server_options *options)
{
    const char *problem = alr_check_answer(options);
    if (problem != NULL) {
        return alr_program_error(problem);
    }
    return printf("The Target Tool answers on port %u.\n", (unsigned int)options->port) > 0 && fflush(stdout) == 0
               ? EXIT_SUCCESS
               : ALR_EXIT_ERROR;
}
