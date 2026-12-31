#include "target/update_run.h"

#include <assert.h>
#include <stdio.h>
#include <string.h>

#include "access/file_hash.h"
#include "common/limits.h"
#include "common/program.h"
#include "platform/files.h"
#include "platform/program_file.h"
#include "platform/successor.h"
#include "target/check.h"

/* The hash of the last program that did not start. So a Controller does not send it again and again. */
#define FAILED_FILE "update_failed"

enum { WAIT_MS = 20, NUMBER_CHARS = 12 };

static struct alr_successor successor;

static void report(const char *text)
{
    (void)fprintf(stderr, "update: %s\n", text); /* Only for the log of the service. */
}

bool alr_update_failed_before(const char *folder, const uint8_t *hash)
{
    char path[ALR_MAX_PATH_BYTES];
    uint8_t failed[ALR_FILE_HASH_BYTES];
    size_t size = 0;
    return alr_path_join(folder, FAILED_FILE, path, sizeof path) &&
           alr_file_read(path, failed, sizeof failed, &size) == ALR_FILE_OK && size == sizeof failed &&
           memcmp(failed, hash, sizeof failed) == 0;
}

/* NULL: no program failed. */
static void save_failed(const char *folder, const uint8_t *hash)
{
    char path[ALR_MAX_PATH_BYTES];
    if (!alr_path_join(folder, FAILED_FILE, path, sizeof path) ||
        !(hash == NULL ? alr_file_remove(path) : alr_file_write(path, hash, ALR_FILE_HASH_BYTES))) {
        report("The state folder cannot be changed.");
    }
}

static bool start(const struct alr_server_options *options)
{
    char port[NUMBER_CHARS];
    char parent[NUMBER_CHARS];
    /* Both texts always fit. */
    (void)snprintf(port, sizeof port, "%u", (unsigned int)options->port);
    (void)snprintf(parent, sizeof parent, "%lu", (unsigned long)alr_platform_process_id());
    const char *const arguments[] = {"run",      "--state",         options->folder,
                                     "--address", options->address, "--port",
                                     port,       "--parent",        parent,
                                     options->account == NULL ? NULL : "--account", options->account,
                                     NULL};
    return alr_successor_start(&successor, alr_program_file_installed(), arguments);
}

/* Returns NULL, or the problem. */
static const char *check_start(const struct alr_server_options *options)
{
    static const char ready[] = "ready on port ";
    const uint64_t end = alr_platform_now_ms() + ALR_UPDATE_START_MS;
    uint32_t code = 0;
    const char *line = alr_successor_line(&successor);
    while (line == NULL && alr_platform_now_ms() < end) {
        if (alr_successor_ended(&successor, WAIT_MS, &code)) {
            return "The new version ended.";
        }
        line = alr_successor_line(&successor);
    }
    if (line == NULL || strncmp(line, ready, sizeof ready - 1) != 0) {
        return "The new version did not start in time.";
    }
    return alr_check_answer(options);
}

static bool start_and_check(const struct alr_server_options *options)
{
    const char *problem = start(options) ? check_start(options) : "The program cannot start.";
    if (problem == NULL) {
        return true;
    }
    report(problem);
    alr_successor_stop(&successor);
    return false;
}

/* False: the old program is in its place again, or it never left it. */
static bool use_new_file(const struct alr_server_options *options)
{
    uint8_t hash[ALR_FILE_HASH_BYTES];
    uint64_t size = 0;
    if (!alr_file_hash(alr_program_file_new(ALR_NEW_PROGRAM), hash, &size) || !alr_program_file_replace()) {
        report("The program file cannot be replaced.");
        alr_program_file_discard();
        return false;
    }
    if (start_and_check(options)) {
        alr_program_file_keep();
        if (!alr_program_file_replace_script()) {
            report("The copy of the setup script cannot be replaced.");
        }
        save_failed(options->folder, NULL);
        return true;
    }
    save_failed(options->folder, hash);
    if (!alr_program_file_restore()) {
        report("The old program file cannot come back.");
    }
    alr_program_file_discard();
    return false;
}

int alr_update_run(const struct alr_server_options *options)
{
    assert(options != NULL && options->port != 0 && options->parent == 0);
    uint32_t code = ALR_EXIT_UPDATE;
    /* Each pass is one update. */
    while (code == ALR_EXIT_UPDATE) {
        if (!use_new_file(options) && !start_and_check(options)) {
            return alr_program_error("The Target Tool cannot start again after an update.");
        }
        (void)alr_successor_ended(&successor, ALR_SUCCESSOR_FOREVER, &code); /* It has no time limit. */
    }
    return (int)code;
}
