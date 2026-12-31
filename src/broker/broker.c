#include "broker/broker.h"

#include <assert.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "broker/relays.h"
#include "broker/targets.h"
#include "common/endpoint.h"
#include "common/program.h"
#include "link/local.h"
#include "platform/files.h"
#include "platform/io.h"

enum { LOCK_TRY_MS = 50 };

static struct alr_local clients[ALR_MAX_LOCAL_CLIENTS];
static struct alr_stream streams[ALR_MAX_RELAYS];
static bool stopping;

void alr_broker_stop(void)
{
    stopping = true;
}

bool alr_broker_has_one_client(void)
{
    size_t found = 0;
    for (size_t i = 0; i < ALR_MAX_LOCAL_CLIENTS; i++) {
        found += clients[i].io != NULL ? 1U : 0U;
    }
    return found == 1;
}

static bool accept_clients(struct alr_io *listener)
{
    bool accepted = false;
    for (size_t i = 0; i < ALR_MAX_LOCAL_CLIENTS; i++) {
        if (clients[i].io != NULL) {
            continue;
        }
        struct alr_io *io = alr_io_accept(listener);
        if (io == NULL) {
            break;
        }
        alr_local_open(&clients[i], io, false, streams, ALR_MAX_RELAYS);
        accepted = true;
    }
    return accepted;
}

static void close_client(struct alr_local *client)
{
    alr_relays_drop(&client->link);
    alr_local_close(client);
}

static bool step_clients(uint64_t now)
{
    bool moved = false;
    for (size_t i = 0; i < ALR_MAX_LOCAL_CLIENTS; i++) {
        if (clients[i].io == NULL) {
            continue;
        }
        moved = alr_local_step(&clients[i]) || moved;
        if (alr_local_failed(&clients[i])) {
            close_client(&clients[i]);
            moved = true;
        } else if (!stopping) {
            moved = alr_relays_accept(&clients[i].link, now) || moved;
        }
    }
    return moved;
}

static void serve(struct alr_io *listener, uint64_t idle_ms)
{
    uint64_t last_request = alr_platform_now_ms();
    /* The main event loop. Each pass has a limit. */
    while (!stopping) {
        const uint64_t now = alr_platform_now_ms();
        bool moved = accept_clients(listener);
        moved = step_clients(now) || moved;
        moved = alr_targets_step(now) || moved;
        moved = alr_relays_step() || moved;
        if (alr_relays_busy()) {
            last_request = now;
        } else if (now - last_request >= idle_ms) {
            break;
        }
        alr_io_wait(moved ? 0 : ALR_LOOP_MS);
    }
}

/* Sends the results that are ready. */
static void send_last_results(void)
{
    const uint64_t end = alr_platform_now_ms() + ALR_CLOSE_MS;
    bool waits = true;
    while (waits && alr_platform_now_ms() < end) {
        bool moved = alr_relays_step();
        moved = step_clients(alr_platform_now_ms()) || moved;
        waits = false;
        for (size_t i = 0; i < ALR_MAX_LOCAL_CLIENTS; i++) {
            waits = waits || (clients[i].io != NULL && !alr_local_flushed(&clients[i]));
        }
        if (waits) {
            alr_io_wait(moved ? 0 : ALR_LOOP_MS);
        }
    }
    for (size_t i = 0; i < ALR_MAX_LOCAL_CLIENTS; i++) {
        if (clients[i].io != NULL) {
            close_client(&clients[i]);
        }
    }
}

static int run_with_lock(const char *folder, uint32_t idle_seconds)
{
    char endpoint_path[ALR_MAX_PATH_BYTES];
    char endpoint[ALR_MAX_PATH_BYTES];
    if (!alr_path_join(folder, ALR_ENDPOINT_FILE, endpoint_path, sizeof endpoint_path) || !alr_io_start()) {
        return alr_program_error("The Broker cannot start its network functions.");
    }
    if (!alr_targets_start(folder)) {
        return alr_program_error("The key file in the state folder cannot be used.");
    }
    struct alr_io *listener = alr_io_listen_local(folder, endpoint, sizeof endpoint);
    if (listener == NULL) {
        return alr_program_error("The Broker cannot make its local connection. "
                                 "On Linux the path of the state folder is possibly too long.");
    }
    if (!alr_file_write(endpoint_path, (const uint8_t *)endpoint, strlen(endpoint))) {
        return alr_program_error("The Broker cannot write to its state folder.");
    }
    serve(listener, (uint64_t)idle_seconds * 1000U);
    /* From here the CLI starts a new Broker, which waits for the lock. */
    const bool removed = alr_file_remove(endpoint_path);
    alr_io_close(listener);
    send_last_results();
    alr_targets_stop();
    alr_io_stop();
    return removed ? EXIT_SUCCESS : alr_program_error("The Broker cannot delete its endpoint file.");
}

/* Returns false if another Broker runs. A Broker that stops has no endpoint file, but still the lock. */
static bool take_lock(const char *folder, struct alr_lock *lock)
{
    char path[ALR_MAX_PATH_BYTES];
    char endpoint_path[ALR_MAX_PATH_BYTES];
    uint8_t endpoint[ALR_MAX_PATH_BYTES];
    size_t size = 0;
    if (!alr_path_join(folder, ALR_BROKER_LOCK_FILE, path, sizeof path) ||
        !alr_path_join(folder, ALR_ENDPOINT_FILE, endpoint_path, sizeof endpoint_path)) {
        return false;
    }
    const uint64_t end = alr_platform_now_ms() + ALR_BROKER_LOCK_MS;
    while (alr_platform_now_ms() < end) {
        if (alr_file_lock(path, LOCK_TRY_MS, lock)) {
            return true;
        }
        if (alr_file_read(endpoint_path, endpoint, sizeof endpoint, &size) == ALR_FILE_OK) {
            return false;
        }
    }
    return false;
}

int alr_broker_run(const char *folder, uint32_t idle_seconds)
{
    assert(folder != NULL && idle_seconds > 0);
    char path[ALR_MAX_PATH_BYTES];
    struct alr_lock lock;
    if (!alr_folder_create(folder)) {
        return alr_program_error("The state folder cannot be used.");
    }
    if (!take_lock(folder, &lock)) {
        return EXIT_SUCCESS;
    }
    if (!alr_path_join(folder, ALR_BROKER_ERROR_FILE, path, sizeof path) || !alr_platform_errors_to_file(path)) {
        return ALR_EXIT_ERROR;
    }
    /* The end of the process gives the lock back. So a free lock means that the Broker left nothing. */
    return run_with_lock(folder, idle_seconds);
}
