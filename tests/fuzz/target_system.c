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

/* Only a holder starts commands, and holders.c takes its place. So no function of a process does anything here. */

struct alr_process *alr_process_start(const struct alr_process_options *options)
{
    (void)options;
    return NULL;
}

struct alr_io *alr_process_io(const struct alr_process *process, enum alr_process_stream stream)
{
    (void)process;
    (void)stream;
    return NULL;
}

void alr_process_close_io(struct alr_process *process, enum alr_process_stream stream)
{
    (void)process;
    (void)stream;
}

enum alr_process_state alr_process_state(struct alr_process *process, uint32_t *code)
{
    (void)process;
    *code = 0;
    return ALR_PROCESS_ENDED;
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
    (void)process;
}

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
