/* Takes the place of the parts of the platform layer that start a program or change the installation. So no input can
 * run a command. */

#include <stddef.h>

#include "network.h"
#include "platform/process.h"
#include "platform/program_file.h"
#include "platform/service.h"
#include "platform/successor.h"
#include "platform/uninstall.h"
#include "target/update_run.h"

enum { PROCESSES = ALR_MAX_REQUESTS };

struct alr_process {
    bool used;
    struct alr_io *streams[ALR_PROCESS_STREAMS];
};

static struct alr_process processes[PROCESSES];

/* A program that prints one line and reads its input to the end. The helper of the system operations (own_account) has
 * no input, so it ends immediately. */
struct alr_process *alr_process_start(const struct alr_process_options *options)
{
    static const uint8_t line[] = "output\n";
    for (size_t i = 0; i < PROCESSES; i++) {
        struct alr_process *process = &processes[i];
        if (process->used) {
            continue;
        }
        process->used = true;
        process->streams[ALR_PROCESS_STDERR] = NULL;
        process->streams[ALR_PROCESS_STDIN] = options->own_account ? NULL : fuzz_connect(FUZZ_PIPE);
        process->streams[ALR_PROCESS_STDOUT] = fuzz_connect(FUZZ_PIPE);
        if (process->streams[ALR_PROCESS_STDOUT] != NULL) {
            fuzz_give(process->streams[ALR_PROCESS_STDOUT], line, sizeof line - 1);
            process->streams[ALR_PROCESS_STDOUT]->ended = true;
        }
        return process;
    }
    return NULL;
}

struct alr_io *alr_process_io(const struct alr_process *process, enum alr_process_stream stream)
{
    return process->streams[stream];
}

void alr_process_close_io(struct alr_process *process, enum alr_process_stream stream)
{
    if (process->streams[stream] != NULL) {
        alr_io_close(process->streams[stream]);
        process->streams[stream] = NULL;
    }
}

enum alr_process_state alr_process_state(struct alr_process *process, uint32_t *code)
{
    *code = 3;
    return process->streams[ALR_PROCESS_STDIN] == NULL ? ALR_PROCESS_ENDED : ALR_PROCESS_RUNS;
}

const char *alr_process_error(const struct alr_process *process)
{
    (void)process;
    return "";
}

void alr_process_kill(struct alr_process *process)
{
    (void)process;
}

void alr_process_close(struct alr_process *process)
{
    for (int i = 0; i < ALR_PROCESS_STREAMS; i++) {
        alr_process_close_io(process, (enum alr_process_stream)i);
    }
    process->used = false;
}

/* holders.c has alr_process_detach. */
bool alr_process_report(const char *text)
{
    (void)text;
    return false;
}

bool alr_program_file_start(void)
{
    return true;
}

const char *alr_program_file_installed(void)
{
    return "/program";
}

const char *alr_program_file_new(enum alr_new_file file)
{
    (void)file;
    return "/program.new"; /* It does not exist, so the hash is never correct. */
}

const char *alr_program_file_system(void)
{
    return "linux-x64";
}

bool alr_program_file_open(enum alr_new_file file)
{
    (void)file;
    return true;
}

bool alr_program_file_write(const uint8_t *data, size_t size)
{
    (void)data;
    (void)size;
    return true;
}

bool alr_program_file_close(void)
{
    return true;
}

void alr_program_file_discard(void)
{
}

bool alr_successor_start(struct alr_successor *successor, const char *program, const char *const *arguments)
{
    (void)successor;
    (void)program;
    (void)arguments;
    return false;
}

const char *alr_successor_line(struct alr_successor *successor)
{
    (void)successor;
    return NULL;
}

bool alr_successor_ended(struct alr_successor *successor, uint32_t wait_ms, uint32_t *code)
{
    (void)successor;
    (void)wait_ms;
    *code = 1;
    return true;
}

void alr_successor_stop(struct alr_successor *successor)
{
    successor->running = false;
}

enum alr_uninstall_status alr_uninstall_start(const char *state_folder)
{
    (void)state_folder;
    return ALR_UNINSTALL_NOT_INSTALLED;
}

void alr_service_ready(void)
{
}

bool alr_update_failed_before(const char *folder, const uint8_t *hash)
{
    (void)folder;
    (void)hash;
    return false;
}

int alr_update_run(const struct alr_server_options *options)
{
    (void)options;
    return 0;
}
