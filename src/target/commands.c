#include "target/commands.h"

#include <assert.h>
#include <stdio.h>

#include "common/bytes.h"
#include "common/fields.h"
#include "link/local.h"
#include "platform/memory.h"
#include "platform/platform.h"
#include "platform/store.h"
#include "target/holder.h"
#include "target/holder_start.h"
#include "target/jobs.h"

struct alr_command {
    enum alr_command_phase phase;
    bool left; /* The caller does not need it now. */
    uint32_t number;
    uint32_t code;
    uint64_t position;
    uint64_t deadline; /* For the start, and after <left>. */
    struct alr_holder_start start;
    struct alr_local local;  /* No connection if its io is NULL. */
    struct alr_stream *run;  /* NULL: the request was not sent. */
    struct alr_job *job;     /* The place for the Job, while the holder makes it. */
    struct alr_stream stream[1];
    size_t request_size;
    uint8_t request[ALR_BLOCK_BYTES];
    char folder[ALR_MAX_PATH_BYTES];
    char error[ALR_MAX_RESULT_TEXT_BYTES + 1];
};

static struct alr_command *commands; /* ALR_MAX_REQUESTS entries. */

/* A holder that waits for the next command, because the start of a process needs a large part of the time of a
 * short command. The first command makes it. */
static struct {
    struct alr_command *command; /* Its phase is SPARE. NULL: there is none. */
    bool due;                    /* A command used it, so make a new one. */
    uint64_t time;               /* Do not wait longer for the end of that command. */
} spare;

bool alr_commands_open(void)
{
    commands = alr_start_memory(ALR_MAX_REQUESTS, sizeof *commands);
    return commands != NULL;
}

/* The end of the connection. A holder whose command is not a Job then stops it and deletes its folder. */
static void disconnect(struct alr_command *command)
{
    alr_holder_start_stop(&command->start);
    if (command->local.io != NULL) {
        alr_local_close(&command->local);
    }
    command->run = NULL;
    if (command->job != NULL) {
        alr_job_release(command->job);
        command->job = NULL;
    }
}

static void end(struct alr_command *command, enum alr_command_phase phase)
{
    disconnect(command);
    if (command == spare.command) {
        spare.command = NULL;
    }
    command->phase = command->left ? ALR_COMMAND_FREE : phase;
}

static void fail(struct alr_command *command, const char *text)
{
    /* A text that is too long is cut. */
    (void)snprintf(command->error, sizeof command->error, "%s", text);
    end(command, ALR_COMMAND_FAILED);
}

/* Starts a holder with no command. NULL: all entries are in use. */
static struct alr_command *new_command(void)
{
    struct alr_command *command = NULL;
    for (size_t i = 0; i < ALR_MAX_REQUESTS && command == NULL; i++) {
        command = commands[i].phase == ALR_COMMAND_FREE ? &commands[i] : NULL;
    }
    if (command == NULL) {
        return NULL;
    }
    command->phase = ALR_COMMAND_SPARE;
    command->left = false;
    command->position = 0;
    command->deadline = alr_platform_now_ms() + ALR_HOLDER_START_MS;
    command->start.report = NULL;
    command->local.io = NULL;
    command->run = NULL;
    command->job = NULL;
    if (!alr_job_new_folder(&command->number, command->folder, sizeof command->folder)) {
        fail(command, "The Target cannot make a folder for the command. Its disk is possibly full.");
    } else if (!alr_holder_start(&command->start, command->folder)) {
        (void)alr_store_remove(command->folder); /* The next Target Tool tries it again. */
        fail(command, "The Target cannot start a process for the command.");
    }
    return command;
}

struct alr_command *alr_command_start(const uint8_t *request, size_t size, const char **error)
{
    const uint64_t now = alr_platform_now_ms();
    if (size > sizeof commands->request - sizeof(uint16_t)) {
        *error = "The command is too long.";
        return NULL;
    }
    if (spare.command != NULL && spare.command->local.io != NULL) {
        (void)alr_local_step(&spare.command->local); /* It finds a holder that ended. */
        if (alr_local_failed(&spare.command->local)) {
            end(spare.command, ALR_COMMAND_FREE);
        }
    }
    struct alr_command *command = spare.command == NULL ? new_command() : spare.command;
    if (command == NULL) {
        *error = "Too many commands run on the Target.";
        return NULL;
    }
    spare.command = NULL;
    spare.due = true;
    spare.time = now + ALR_SPARE_HOLDER_MS;
    if (command->phase == ALR_COMMAND_SPARE) {
        command->phase = ALR_COMMAND_STARTS;
        command->deadline = now + ALR_HOLDER_START_MS;
        alr_put_u16(command->request, ALR_HOLDER_RUN);
        alr_copy(command->request + sizeof(uint16_t), request, size);
        command->request_size = sizeof(uint16_t) + size;
    }
    return command;
}

void alr_commands_prepare(void)
{
    bool busy = false;
    if (!spare.due || spare.command != NULL) {
        return;
    }
    for (size_t i = 0; i < ALR_MAX_REQUESTS; i++) {
        busy = busy || commands[i].phase == ALR_COMMAND_STARTS || commands[i].phase == ALR_COMMAND_RUNS;
    }
    if (busy && alr_platform_now_ms() < spare.time) {
        return;
    }
    spare.due = false; /* After an error, the next command tries it again. */
    struct alr_command *command = new_command();
    if (command != NULL && command->phase == ALR_COMMAND_SPARE) {
        spare.command = command;
    } else if (command != NULL) {
        command->phase = ALR_COMMAND_FREE;
    }
}

void alr_command_leave(struct alr_command *command)
{
    assert(!command->left && command->phase != ALR_COMMAND_FREE);
    command->left = true;
    /* A new holder deletes its folder only after a connection. And the holder possibly made the Job already. */
    const bool waits = command->start.report != NULL || command->job != NULL;
    if (command->job != NULL) {
        command->deadline = alr_platform_now_ms() + ALR_CLOSE_MS;
    }
    if (!waits) {
        end(command, ALR_COMMAND_FREE);
    }
}

/* The events of the holder. */
static void read_notes(struct alr_command *command)
{
    struct alr_chunk chunk;
    struct alr_field field;
    /* The window of the stream limits the number of packets. */
    while (alr_stream_peek(command->run, &chunk) && (chunk.channel == 0 || command->left)) {
        size_t at = 0;
        while (chunk.channel == 0 && alr_fields_next(chunk.data, chunk.size, &at, &field)) {
            if (field.tag == ALR_HOLDER_POSITION) {
                command->position = alr_field_number(&field);
                command->phase = ALR_COMMAND_RUNS;
            } else if (field.tag == ALR_HOLDER_NOT_KEPT && command->job != NULL) {
                alr_job_release(command->job);
                command->job = NULL;
            }
        }
        alr_stream_consume(command->run, chunk.size);
    }
}

static void take_result(struct alr_command *command, const struct alr_result *result)
{
    command->code = result->code;
    if (result->status == ALR_STATUS_OK) {
        end(command, ALR_COMMAND_ENDED);
    } else if (result->status == ALR_STATUS_BECAME_JOB && command->job != NULL &&
               alr_job_adopt(command->job, command->position)) {
        command->job = NULL;
        end(command, ALR_COMMAND_JOB);
    } else {
        fail(command, result->text);
    }
}

static bool step_start(struct alr_command *command, uint64_t now)
{
    struct alr_io *io = NULL;
    const char *error = NULL;
    const bool spares = command->phase == ALR_COMMAND_SPARE;
    const bool moved = alr_holder_start_step(&command->start, &io, &error);
    if (error == NULL && io == NULL && now >= command->deadline) {
        error = "The process of the command did not start in time.";
    }
    if (error != NULL) {
        (void)alr_store_remove(command->folder); /* The next Target Tool tries it again. */
        fail(command, error);
        if (spares) {
            command->phase = ALR_COMMAND_FREE;
        }
        return true;
    }
    if (io != NULL) {
        alr_local_open(&command->local, io, true, command->stream, 1);
        if (command->left) {
            end(command, ALR_COMMAND_FREE);
        }
    }
    return moved;
}

static bool step(struct alr_command *command, uint64_t now)
{
    if (command->start.report != NULL) {
        return step_start(command, now);
    }
    if (command->phase == ALR_COMMAND_SPARE) {
        const bool changed = alr_local_step(&command->local);
        if (alr_local_failed(&command->local)) {
            end(command, ALR_COMMAND_FREE);
        }
        return changed;
    }
    if (command->run == NULL) {
        command->run = alr_stream_open(&command->local.link, command->request, command->request_size);
        assert(command->run != NULL); /* It is the first stream of the connection. */
    }
    const bool moved = alr_local_step(&command->local);
    read_notes(command);
    /* The result and the end of the connection can come together, so look at the result first. */
    const struct alr_result *result = alr_stream_result(command->run);
    if (result != NULL) {
        take_result(command, result);
        return true;
    }
    if (alr_local_failed(&command->local) || (command->left && (command->job == NULL || now >= command->deadline))) {
        /* The holder can make the Job without an answer. */
        if (command->job != NULL && alr_job_adopt(command->job, command->position)) {
            command->job = NULL;
        }
        fail(command, "The process of the command ended.");
        return true;
    }
    return moved;
}

bool alr_commands_step(void)
{
    const uint64_t now = alr_platform_now_ms();
    bool moved = false;
    for (size_t i = 0; i < ALR_MAX_REQUESTS; i++) {
        const enum alr_command_phase phase = commands[i].phase;
        if (phase == ALR_COMMAND_SPARE || phase == ALR_COMMAND_STARTS || phase == ALR_COMMAND_RUNS) {
            moved = step(&commands[i], now) || moved;
        }
    }
    return moved;
}

enum alr_command_phase alr_command_phase(const struct alr_command *command)
{
    return command->phase;
}

struct alr_stream *alr_command_stream(const struct alr_command *command)
{
    return command->phase == ALR_COMMAND_RUNS ? command->run : NULL;
}

bool alr_command_keep(struct alr_command *command)
{
    assert(command->phase == ALR_COMMAND_RUNS && command->job == NULL);
    command->job = alr_job_reserve(command->number, command->request + sizeof(uint16_t));
    if (command->job == NULL) {
        return false;
    }
    alr_stream_cancel(command->run); /* See ALR_HOLDER_RUN. */
    return true;
}

bool alr_command_keeps(const struct alr_command *command)
{
    return command->job != NULL;
}

uint32_t alr_command_number(const struct alr_command *command)
{
    return command->number;
}

uint64_t alr_command_position(const struct alr_command *command)
{
    return command->position;
}

uint32_t alr_command_code(const struct alr_command *command)
{
    return command->code;
}

const char *alr_command_error(const struct alr_command *command)
{
    return command->error;
}
