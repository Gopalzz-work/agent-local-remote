#include "target/server.h"

#include <assert.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "access/identity.h"
#include "common/program.h"
#include "link/secure.h"
#include "platform/io.h"
#include "target/jobs.h"
#include "target/requests.h"

struct server {
    const char *folder;
    struct alr_io *listener;
    struct alr_tls_context tls;
    /* An entry is free if its io is NULL. */
    struct alr_secure controllers[ALR_MAX_CONTROLLERS];
};

static struct server server;
static struct alr_stream streams[ALR_MAX_REQUESTS];

static bool accept_controllers(uint64_t now)
{
    bool accepted = false;
    for (size_t i = 0; i < ALR_MAX_CONTROLLERS; i++) {
        if (server.controllers[i].io != NULL) {
            continue;
        }
        struct alr_io *io = alr_io_accept(server.listener);
        if (io == NULL) {
            break;
        }
        accepted = true;
        if (!alr_secure_open(&server.controllers[i], io, &server.tls, streams, ALR_MAX_REQUESTS, now)) {
            (void)fprintf(stderr, "error: A new connection got no memory.\n"); /* Only for the log. */
        }
    }
    return accepted;
}

/* The only place that gives a Controller access. The key must be in the list, with no exception. */
static void check_key(struct alr_secure *secure, uint64_t now)
{
    uint8_t id[ALR_TLS_KEY_ID_BYTES];
    if (alr_tls_peer_id(&secure->tls, id) && alr_trusted(server.folder, ALR_TRUSTED_CONTROLLERS, id)) {
        alr_secure_admit(secure);
    } else {
        alr_secure_refuse(secure, "The key of the Controller is not in the list.", now);
    }
}

bool alr_server_controller(const struct alr_link *link, uint8_t id[ALR_TLS_KEY_ID_BYTES])
{
    for (size_t i = 0; i < ALR_MAX_CONTROLLERS; i++) {
        if (&server.controllers[i].link == link) {
            return alr_tls_peer_id(&server.controllers[i].tls, id);
        }
    }
    return false;
}

static bool step_controller(struct alr_secure *secure, uint64_t now)
{
    bool moved = alr_secure_step(secure, now);
    if (secure->phase == ALR_SECURE_CHECK_KEY) {
        check_key(secure, now);
        moved = true;
    }
    if (secure->phase == ALR_SECURE_READY) {
        moved = alr_requests_accept(&secure->link) || moved;
    }
    if (secure->phase == ALR_SECURE_STOPPING || secure->phase == ALR_SECURE_CLOSED) {
        alr_requests_drop(&secure->link);
    }
    if (secure->phase == ALR_SECURE_CLOSED) {
        alr_secure_close(secure);
        moved = true;
    }
    return moved;
}

static _Noreturn void serve(void)
{
    /* The main event loop. Each pass has a limit, and the process ends from outside. */
    for (;;) {
        const uint64_t now = alr_platform_now_ms();
        bool moved = accept_controllers(now);
        for (size_t i = 0; i < ALR_MAX_CONTROLLERS; i++) {
            if (server.controllers[i].io != NULL) {
                moved = step_controller(&server.controllers[i], now) || moved;
            }
        }
        moved = alr_jobs_step() || moved;
        moved = alr_requests_step() || moved;
        alr_io_wait(moved ? 0 : ALR_LOOP_MS);
    }
}

int alr_server_run(const struct alr_server_options *options)
{
    assert(options != NULL && options->folder != NULL && options->address != NULL);
    struct alr_tls_identity identity;
    server.folder = options->folder;
    if (!alr_identity_open(options->folder, &identity)) {
        return alr_program_error("The key file in the state folder cannot be used.");
    }
    const bool ready = alr_tls_context_open(&server.tls, ALR_TLS_TARGET, &identity);
    alr_tls_identity_free(&identity);
    if (!ready || !alr_io_start()) {
        return alr_program_error("The Target Tool cannot start its network functions.");
    }
    if (!alr_jobs_open(options->folder)) {
        return alr_program_error("The Target Tool cannot use the folder of the Jobs.");
    }
    uint16_t port = 0;
    server.listener = alr_io_listen_tcp(options->address, options->port, &port);
    if (server.listener == NULL) {
        return alr_program_error("The address or the port cannot be used.");
    }
    if (printf("ready on port %u\n", (unsigned int)port) < 0 || fflush(stdout) != 0) {
        return EXIT_FAILURE;
    }
    serve();
}
