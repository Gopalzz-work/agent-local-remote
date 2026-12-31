#include <stdio.h>
#include <string.h>

#include "cli/client.h"
#include "cli/commands.h"
#include "cli/output.h"
#include "common/program.h"
#include "common/release.h"
#include "platform/copy.h"
#include "platform/files.h"
#include "platform/process.h"
#include "platform/records.h"

/* Runs a Script: a JavaScript program from the standard input. Bun runs script/main.ts, which gives the Script
 * its functions. See script/alr.d.ts. This program moves the input and the output, so a Script has the same
 * output limit, JSON option and log as each other command. */

enum { OUTPUTS = 2, OPTION_BYTES = 32 };

struct output {
    bool ended;
    bool empty; /* The last read found nothing. */
};

struct script {
    struct alr_process *process;
    struct alr_io *input; /* NULL: no more input. */
    size_t input_start;
    size_t input_size;
    bool input_ended; /* Bun knows it. */
    bool ended;
    bool failed;
    uint64_t end_time;
    struct output outputs[OUTPUTS];
    uint8_t input_data[ALR_BLOCK_BYTES];
};

static struct script script;

static bool move_input(void)
{
    struct alr_io *to = alr_process_io(script.process, ALR_PROCESS_STDIN);
    if (script.input_size == 0 && script.input != NULL) {
        script.input_start = 0;
        if (alr_io_read(script.input, script.input_data, sizeof script.input_data, &script.input_size) ==
            ALR_IO_CLOSED) {
            alr_io_close(script.input);
            script.input = NULL;
        }
    }
    if (script.input_size > 0) {
        size_t done = 0;
        const enum alr_io_status status =
            to == NULL ? ALR_IO_CLOSED
                       : alr_io_write(to, script.input_data + script.input_start, script.input_size, &done);
        done = status == ALR_IO_CLOSED ? script.input_size : done; /* Bun ended. Its exit code tells more. */
        script.input_start += done;
        script.input_size -= done;
        return done > 0;
    }
    if (script.input != NULL || script.input_ended || (to != NULL && alr_io_flush(to) == ALR_IO_WAIT)) {
        return false;
    }
    alr_process_close_io(script.process, ALR_PROCESS_STDIN);
    script.input_ended = true;
    return true;
}

static bool move_output(size_t index)
{
    static uint8_t data[ALR_BLOCK_BYTES];
    struct output *output = &script.outputs[index];
    size_t size = 0;
    if (output->ended) {
        return false;
    }
    struct alr_io *io = alr_process_io(script.process, index == 0 ? ALR_PROCESS_STDOUT : ALR_PROCESS_STDERR);
    const enum alr_io_status status = io == NULL ? ALR_IO_CLOSED : alr_io_read(io, data, sizeof data, &size);
    output->ended = status == ALR_IO_CLOSED;
    output->empty = status == ALR_IO_WAIT;
    if (size > 0 && !alr_output_write(index == 0 ? ALR_OUTPUT_STDOUT : ALR_OUTPUT_STDERR, data, size)) {
        script.failed = true;
    }
    return size > 0;
}

/* A program that the Script started can keep the output open. Do not wait for it. */
static bool output_complete(void)
{
    const bool time_over = alr_platform_now_ms() >= script.end_time + ALR_COMMAND_GRACE_MS;
    for (size_t i = 0; i < OUTPUTS; i++) {
        if (!script.outputs[i].ended && !(time_over && script.outputs[i].empty)) {
            return false;
        }
    }
    return true;
}

/* Returns the exit code of the command. */
static int wait_for_end(void)
{
    uint32_t code = 0;
    while (!script.ended || !output_complete()) {
        if (!script.ended) {
            /* Before the reads: they then find all output of the Script. */
            const enum alr_process_state state = alr_process_state(script.process, &code);
            if (state == ALR_PROCESS_FAILED) {
                return alr_program_error(alr_process_error(script.process));
            }
            script.ended = state == ALR_PROCESS_ENDED;
            script.end_time = alr_platform_now_ms();
        }
        bool moved = move_input();
        for (size_t i = 0; i < OUTPUTS; i++) {
            moved = move_output(i) || moved;
        }
        if (script.failed) {
            alr_process_kill(script.process);
            return alr_program_error("The output of the Script cannot be written.");
        }
        alr_io_wait(moved ? 0 : (script.ended ? ALR_COMMAND_GRACE_MS : ALR_LOOP_MS));
    }
    return alr_output_remote_code(code);
}

/* The files that Bun needs. The current folder can have the files of another person, for example a repo. So Bun must
 * not use its settings, because they can start a program before the Script. */
struct library {
    char main[ALR_MAX_PATH_BYTES];
    char config[ALR_MAX_PATH_BYTES];
    char typescript[ALR_MAX_PATH_BYTES];
};

static bool find_library(struct library *library)
{
    return alr_copy_source("script/main.ts", library->main, sizeof library->main) &&
           alr_copy_exists(library->main) &&
           alr_copy_source("script/bunfig.toml", library->config, sizeof library->config) &&
           alr_copy_exists(library->config) &&
           alr_copy_source("script/tsconfig.json", library->typescript, sizeof library->typescript) &&
           alr_copy_exists(library->typescript);
}

static int start(const char *bun, const struct library *library, const char *folder, const char *target)
{
    char current[ALR_MAX_PATH_BYTES];
    char config[ALR_MAX_PATH_BYTES + OPTION_BYTES];
    char typescript[ALR_MAX_PATH_BYTES + OPTION_BYTES];
    (void)snprintf(config, sizeof config, "--config=%s", library->config); /* Both always fit. */
    (void)snprintf(typescript, sizeof typescript, "--tsconfig-override=%s", library->typescript);
    /* Bun must not load a package from the internet because of a wrong name in an import. */
    const char *const arguments[] = {bun,    config,        typescript, "--no-env-file", "--no-install", library->main,
                                     folder, alr_release(), target,     NULL};
    const char *const environment[] = {NULL};
    if (!alr_platform_current_folder(current, sizeof current)) {
        return alr_program_error("The path of the current folder is too long.");
    }
    script.input = alr_io_open_stdin();
    if (script.input == NULL) {
        return alr_program_error("The standard input cannot be read. Send the Script there.");
    }
    const struct alr_process_options options = {
        .arguments = arguments, .environment = environment, .folder = current};
    script.process = alr_process_start(&options);
    if (script.process == NULL) {
        return alr_program_error("Bun cannot be started.");
    }
    const int code = wait_for_end();
    alr_process_close(script.process);
    return code;
}

/* The files of the Scripts. A Script deletes its own file, but not if somebody stops it. */
static bool prepare_folder(const char *folder)
{
    char path[ALR_MAX_PATH_BYTES];
    if (!alr_path_join(folder, "script", path, sizeof path) || !alr_folder_create(path)) {
        return false;
    }
    alr_records_remove_old(path, ALR_OUTPUT_KEEP_SECONDS);
    return true;
}

int alr_command_script(const struct alr_arguments *arguments)
{
    char bun[ALR_MAX_PATH_BYTES];
    static struct library library;
    char folder[ALR_MAX_PATH_BYTES];
    if (arguments->count > 1 || (arguments->count == 1 && arguments->values[0][0] == '\0')) {
        return ALR_EXIT_USAGE;
    }
    if (!alr_platform_find_bun(bun, sizeof bun)) {
        return alr_program_error("Bun is missing on this PC. A Script needs it, but the other commands do not. "
                                 "Install it from https://bun.com and open a new terminal, so that \"bun --version\" "
                                 "works. The Target does not need Bun.");
    }
    if (!find_library(&library)) {
        return alr_program_error("The folder \"script\" is missing beside the program alr. Install alr again.");
    }
    if (!alr_state_folder(folder, sizeof folder) || !prepare_folder(folder)) {
        return alr_program_error("The state folder cannot be used.");
    }
    /* Windows stops all processes of the Script at its end. So the Broker must start here. */
    if (!alr_client_open()) {
        return ALR_EXIT_ERROR;
    }
    /* A connection that stays open would prevent the change of an old Broker by a newer alr. */
    alr_client_close();
    if (!alr_io_start()) {
        return alr_program_error("Bun cannot be started.");
    }
    const int code = start(bun, &library, folder, arguments->count == 1 ? arguments->values[0] : NULL);
    alr_io_stop();
    return code;
}
