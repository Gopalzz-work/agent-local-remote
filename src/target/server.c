#include "platform/memory.h"
#include "target/server.h"

#include <assert.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "access/identity.h"
#include "common/program.h"
#include "link/secure.h"
#include "platform/files.h"
#include "platform/io.h"
#include "platform/program_file.h"
#include "platform/service.h"
#include "target/commands.h"
#include "target/controllers.h"
#include "target/files.h"
#include "target/jobs.h"
#include "target/logins.h"
#include "target/operations.h"
#include "target/requests.h"
#include "target/update_run.h"

enum { PLACES = ALR_LOGIN_PLACES };

/* One connection. It is a guest until its key is known. */
struct controller {
    struct alr_secure secure; /* This place is free if its io is NULL. */
    bool known;
    bool leaves; /* Its access is removed. The connection ends after its last result. */
    uint64_t number; /* A guest with a smaller number is older. */
    uint8_t peer[ALR_IO_ADDRESS_BYTES];
};

struct server {
    const char *folder;
    uint32_t parent; /* From the options. */
    struct alr_io *listener;
    struct alr_tls_context tls;
    uint64_t last_number;
    uint64_t update_at;             /* Not 0: all connections end at this time, for a new version. */
    uint64_t refuse_until;          /* 0: normal work. */
    struct controller *controllers; /* PLACES entries. */
};

static struct server server;
static struct alr_stream *streams; /* ALR_MAX_REQUESTS entries. */

static bool get_memory(void)
{
    server.controllers = alr_start_memory(PLACES, sizeof *server.controllers);
    streams = alr_start_memory(ALR_MAX_REQUESTS, sizeof *streams);
    return server.controllers != NULL && streams != NULL && alr_commands_open() &&
           alr_operations_open();
}

static void close_controller(size_t place)
{
    struct controller *controller = &server.controllers[place];
    alr_requests_drop(&controller->secure.link);
    alr_logins_close(place);
    alr_secure_close(&controller->secure);
}

/* The connections that are guests, or that are not. */
static size_t count(bool known)
{
    size_t found = 0;
    for (size_t i = 0; i < PLACES; i++) {
        found += server.controllers[i].secure.io != NULL && server.controllers[i].known == known ? 1U : 0U;
    }
    return found;
}

static size_t guests_from(const uint8_t peer[ALR_IO_ADDRESS_BYTES])
{
    size_t found = 0;
    for (size_t i = 0; i < PLACES; i++) {
        const struct controller *other = &server.controllers[i];
        found += other->secure.io != NULL && !other->known && memcmp(other->peer, peer, sizeof other->peer) == 0
                     ? 1U
                     : 0U;
    }
    return found;
}

/* The oldest guest from the address that has the most guests. So one PC that opens many connections
 * takes only its own places. */
static size_t guest_to_close(void)
{
    size_t selected = 0;
    size_t most = 0;
    for (size_t i = 0; i < PLACES; i++) {
        const struct controller *guest = &server.controllers[i];
        if (guest->secure.io == NULL || guest->known) {
            continue;
        }
        const size_t same = guests_from(guest->peer);
        if (same > most || (same == most && guest->number < server.controllers[selected].number)) {
            selected = i;
            most = same;
        }
    }
    assert(most > 0); /* The caller found guests. */
    return selected;
}

/* There is always a place for a new connection. Known Controllers never lose theirs. */
static size_t find_place(void)
{
    if (count(false) >= ALR_MAX_GUESTS) {
        const size_t place = guest_to_close();
        close_controller(place);
        return place;
    }
    size_t place = 0;
    while (place < PLACES - 1 && server.controllers[place].secure.io != NULL) {
        place++;
    }
    assert(server.controllers[place].secure.io == NULL);
    return place;
}

static bool accept_controllers(uint64_t now)
{
    for (size_t i = 0; i < ALR_ACCEPTS_PER_PASS; i++) {
        struct alr_io *io = alr_io_accept(server.listener);
        if (io == NULL) {
            return i > 0;
        }
        struct controller *controller = &server.controllers[find_place()];
        controller->known = false;
        controller->leaves = false;
        server.last_number++;
        controller->number = server.last_number;
        alr_io_peer(io, controller->peer);
        if (!alr_secure_open(&controller->secure, io, &server.tls, streams, ALR_MAX_REQUESTS, now)) {
            controller->secure.io = NULL;
            (void)fprintf(stderr, "error: A new connection got no memory.\n"); /* Only for the log. */
        }
    }
    return true;
}

/* If this file exists, compression is off. */
static bool compression_file(char path[ALR_MAX_PATH_BYTES])
{
    return alr_path_join(server.folder, "no_compression", path, ALR_MAX_PATH_BYTES);
}

bool alr_server_compression(void)
{
    char path[ALR_MAX_PATH_BYTES];
    uint8_t content = 0;
    size_t size = 0;
    return compression_file(path) && alr_file_read(path, &content, sizeof content, &size) == ALR_FILE_MISSING;
}

bool alr_server_set_compression(bool on)
{
    char path[ALR_MAX_PATH_BYTES];
    if (!compression_file(path)) {
        return false;
    }
    return on ? alr_file_remove(path) : alr_file_write(path, (const uint8_t *)"\n", 1);
}

/* The only place that gives a Controller access. The key must be in the list, with no exception. A login
 * can only add a key to the list. */
static void check_key(size_t place, uint64_t now)
{
    uint8_t id[ALR_TLS_KEY_ID_BYTES];
    struct controller *controller = &server.controllers[place];
    if (now < server.refuse_until) {
        alr_secure_stop(&controller->secure, "The Target Tool removes itself.", now);
        return;
    }
    if (alr_tls_is_login(&controller->secure.tls)) {
        alr_logins_open(place, &controller->secure);
        return;
    }
    if (!alr_tls_peer_id(&controller->secure.tls, id) ||
        !alr_trusted(server.folder, ALR_TRUSTED_CONTROLLERS, id)) {
        alr_secure_refuse(&controller->secure, "The key of the Controller is not in the list.", now);
        return;
    }
    if (count(true) >= ALR_MAX_CONTROLLERS) {
        alr_secure_stop(&controller->secure, "Too many Controllers are connected.", now);
        return;
    }
    controller->known = true;
    if (!alr_server_compression()) {
        alr_secure_no_compression(&controller->secure);
    }
    alr_secure_admit(&controller->secure);
    alr_controllers_connected(id);
}

bool alr_server_controller(const struct alr_link *link, uint8_t id[ALR_TLS_KEY_ID_BYTES])
{
    for (size_t i = 0; i < PLACES; i++) {
        if (&server.controllers[i].secure.link == link) {
            return alr_tls_peer_id(&server.controllers[i].secure.tls, id);
        }
    }
    return false;
}

uint16_t alr_server_place(const struct alr_link *link)
{
    uint16_t place = 0;
    _Static_assert(PLACES <= UINT16_MAX, "The number must fit.");
    while (place < PLACES - 1 && &server.controllers[place].secure.link != link) {
        place++;
    }
    return place;
}

uint32_t alr_server_service_process(void)
{
    return server.parent != 0 ? server.parent : alr_platform_process_id();
}

const char *alr_server_folder(void)
{
    return server.folder;
}

void alr_server_update(void)
{
    server.update_at = alr_platform_now_ms() + ALR_UPDATE_DRAIN_MS;
    alr_requests_refuse();
}

void alr_server_remove(const uint8_t id[ALR_TLS_KEY_ID_BYTES], const struct alr_stream *last)
{
    assert(id != NULL);
    uint8_t other[ALR_TLS_KEY_ID_BYTES];
    for (size_t i = 0; i < PLACES; i++) {
        struct controller *controller = &server.controllers[i];
        if (controller->secure.io == NULL || !controller->known || !alr_tls_peer_id(&controller->secure.tls, other) ||
            memcmp(other, id, sizeof other) != 0) {
            continue;
        }
        if (last != NULL && last->link == &controller->secure.link) {
            controller->leaves = true;
            alr_requests_drop_others(&controller->secure.link, last);
        } else {
            alr_requests_drop(&controller->secure.link);
            alr_secure_stop(&controller->secure, "The access was removed.", alr_platform_now_ms());
        }
    }
}

void alr_server_refuse_all(void)
{
    server.refuse_until = alr_platform_now_ms() + ALR_UNINSTALL_MS;
}

static bool step_controller(size_t place, uint64_t now)
{
    struct alr_secure *secure = &server.controllers[place].secure;
    bool moved = alr_secure_step(secure, now);
    if (secure->phase == ALR_SECURE_CHECK_KEY) {
        check_key(place, now);
        moved = true;
    }
    moved = alr_logins_step(place, secure, now) || moved;
    if (secure->phase == ALR_SECURE_READY && !server.controllers[place].leaves) {
        moved = alr_requests_accept(&secure->link) || moved;
    } else if (secure->phase == ALR_SECURE_READY && !alr_requests_run(&secure->link)) {
        alr_secure_stop(secure, "The access was removed.", now);
        moved = true;
    }
    if (secure->phase == ALR_SECURE_STOPPING) {
        alr_requests_drop(&secure->link);
    }
    if (secure->phase == ALR_SECURE_CLOSED) {
        close_controller(place);
        moved = true;
    }
    return moved;
}

/* Returns only for a new version. */
static void serve(void)
{
    /* The main event loop. Each pass has a limit, and the process usually ends from outside. */
    for (;;) {
        const uint64_t now = alr_platform_now_ms();
        if (server.update_at != 0 && now >= server.update_at) {
            return;
        }
        bool moved = accept_controllers(now);
        for (size_t i = 0; i < PLACES; i++) {
            if (server.controllers[i].secure.io != NULL) {
                moved = step_controller(i, now) || moved;
            }
        }
        moved = alr_commands_step() || moved;
        moved = alr_jobs_step() || moved;
        moved = alr_files_turn() || moved;
        moved = alr_requests_step() || moved;
        if (!moved && server.update_at == 0) {
            alr_commands_prepare();
        }
        alr_io_wait(moved ? 0 : server.update_at != 0 ? ALR_UPDATE_POLL_MS : ALR_LOOP_MS);
    }
}

/* The new version needs the port, and the holders of the Jobs need their connection. So everything closes. */
static int start_new_version(const struct alr_server_options *options, uint16_t port)
{
    struct alr_server_options same = *options;
    for (size_t i = 0; i < PLACES; i++) {
        if (server.controllers[i].secure.io != NULL) {
            close_controller(i);
        }
    }
    alr_files_close();
    alr_tls_context_close(&server.tls);
    alr_io_stop();
    same.port = port;
    return options->parent != 0 ? ALR_EXIT_UPDATE : alr_update_run(&same);
}

int alr_server_run(const struct alr_server_options *options)
{
    assert(options != NULL && options->folder != NULL && options->address != NULL);
    struct alr_tls_identity identity;
    server.folder = options->folder;
    server.parent = options->parent;
    if (!get_memory()) {
        return alr_program_error("The Target Tool gets no memory.");
    }
    if (!alr_program_file_start()) {
        /* Only for the log. */
        (void)fprintf(stderr, "error: The path of the program is not known, so no update is possible.\n");
    }
    if (!alr_identity_open(options->folder, &identity)) {
        return alr_program_error("The key file in the state folder cannot be used.");
    }
    alr_controllers_start(options->folder);
    if (!alr_logins_start(options->folder, alr_platform_now_ms())) {
        /* Known Controllers can still connect. */
        (void)fprintf(stderr, "error: The file login_delay cannot be used, so each login is refused.\n");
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
        return ALR_EXIT_ERROR;
    }
    alr_service_ready();
    serve();
    return start_new_version(options, port);
}
