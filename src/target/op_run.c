#include <assert.h>
#include <string.h>

#include "common/bytes.h"
#include "common/run.h"
#include "platform/platform.h"
#include "platform/process.h"
#include "target/operations_list.h"

/* Runs a command. The packets are in common/run.h. */

enum { OUTPUTS = 2 };

struct output {
    size_t size; /* Bytes in <data> that wait for the network. */
    bool ended;
    bool empty; /* The last read found nothing. */
    uint8_t data[ALR_BLOCK_BYTES];
};

struct command {
    const struct alr_link *link; /* NULL: this entry is free. */
    struct alr_process *process;
    bool input_ended;
    bool ended;
    bool complete;
    uint32_t code;
    uint64_t end_time;
    size_t late_bytes; /* Output that was read after the end of the command. */
    struct output outputs[OUTPUTS];
};

/* The options of one start, as texts with a null character. */
struct options {
    char text[ALR_BLOCK_BYTES];
    size_t used;
    const char *arguments[ALR_MAX_ARGUMENTS + 1];
    size_t argument_count;
    const char *environment[ALR_MAX_ARGUMENTS + 1];
    size_t environment_count;
    struct alr_process_options process;
};

static struct command commands[ALR_MAX_REQUESTS];

/* A field that can occur one time. */
static bool set_once(const char **place, const char *value)
{
    if (*place != NULL) {
        return false;
    }
    *place = value;
    return true;
}

static bool append(const char **list, size_t *count, const char *value)
{
    if (*count >= ALR_MAX_ARGUMENTS) {
        return false;
    }
    list[*count] = value;
    (*count)++;
    list[*count] = NULL;
    return true;
}

static bool add_field(struct options *options, uint8_t tag, const char *value)
{
    const char *equals = strchr(value, '=');
    switch (tag) {
    case ALR_RUN_COMMAND:
        return set_once(&options->process.command, value);
    case ALR_RUN_ARGUMENT:
        return append(options->arguments, &options->argument_count, value);
    case ALR_RUN_SHELL:
        return value[0] != '\0' && set_once(&options->process.shell, value);
    case ALR_RUN_FOLDER:
        return value[0] != '\0' && set_once(&options->process.folder, value);
    case ALR_RUN_ENVIRONMENT:
        return equals != NULL && equals != value &&
               append(options->environment, &options->environment_count, value);
    case ALR_RUN_ROOT:
        options->process.root = true;
        return value[0] == '\0';
    default:
        return false;
    }
}

static bool read_options(struct options *options, const uint8_t *data, size_t size)
{
    size_t at = 0;
    options->used = 0;
    options->argument_count = 0;
    options->environment_count = 0;
    options->arguments[0] = NULL;
    options->environment[0] = NULL;
    options->process = (struct alr_process_options){.arguments = options->arguments,
                                                    .environment = options->environment};
    while (size - at >= ALR_RUN_FIELD_BYTES) {
        const size_t length = alr_get_u16(data + at + 1);
        const uint8_t *value = data + at + ALR_RUN_FIELD_BYTES;
        char *text = options->text + options->used;
        if (length > size - at - ALR_RUN_FIELD_BYTES || memchr(value, '\0', length) != NULL ||
            length >= sizeof options->text - options->used) {
            return false;
        }
        alr_copy(text, value, length);
        text[length] = '\0';
        options->used += length + 1;
        if (!add_field(options, data[at], text)) {
            return false;
        }
        at += ALR_RUN_FIELD_BYTES + length;
    }
    const bool shell = options->process.command != NULL;
    return at == size && shell == (options->argument_count == 0) &&
           (shell || options->process.shell == NULL);
}

static bool limit_reached(const struct alr_link *link)
{
    size_t count = 0;
    for (size_t i = 0; i < ALR_MAX_REQUESTS; i++) {
        count += commands[i].link == link ? 1U : 0U;
    }
    return count >= ALR_MAX_COMMANDS_PER_CONTROLLER;
}

bool alr_run_start(struct alr_request *request, const uint8_t *arguments, size_t size)
{
    static struct options options;
    if (!read_options(&options, arguments, size)) {
        return false;
    }
    /* The Broker of a Controller has one connection. */
    _Static_assert(ALR_MAX_COMMANDS_PER_CONTROLLER == 16U, "Change the text below too.");
    if (limit_reached(request->stream->link)) {
        alr_request_finish(request, ALR_STATUS_TOO_MANY, 0,
                           "16 commands of this Controller run on the Target. Wait until one ends.");
        return false;
    }
    struct alr_process *process = alr_process_start(&options.process);
    if (process == NULL) {
        alr_request_finish(request, ALR_STATUS_TOO_MANY, 0, "Too many commands run on the Target.");
        return false;
    }
    struct command *command = &commands[request->slot];
    assert(command->link == NULL);
    command->link = request->stream->link;
    command->process = process;
    command->input_ended = false;
    command->ended = false;
    command->complete = false;
    command->code = 0;
    command->late_bytes = 0;
    for (size_t i = 0; i < OUTPUTS; i++) {
        command->outputs[i].size = 0;
        command->outputs[i].ended = false;
        command->outputs[i].empty = false;
    }
    return true;
}

static bool move_input(struct alr_stream *stream, struct command *command)
{
    struct alr_chunk chunk;
    struct alr_io *io = alr_process_io(command->process, ALR_PROCESS_STDIN);
    if (alr_stream_peek(stream, &chunk)) {
        size_t done = 0;
        const enum alr_io_status status =
            io == NULL ? ALR_IO_CLOSED : alr_io_write(io, chunk.data, chunk.size, &done);
        /* The command does not want more input. This is not an error, but the data must go away. */
        done = status == ALR_IO_CLOSED ? chunk.size : done;
        alr_stream_consume(stream, done);
        return done > 0;
    }
    if (command->input_ended || !alr_stream_ended(stream) ||
        (io != NULL && alr_io_flush(io) == ALR_IO_WAIT)) {
        return false;
    }
    alr_process_close_io(command->process, ALR_PROCESS_STDIN);
    command->input_ended = true;
    return true;
}

static bool move_output(struct alr_stream *stream, struct command *command, size_t index)
{
    struct output *output = &command->outputs[index];
    const bool out = index == 0;
    if (output->size == 0 && !output->ended) {
        struct alr_io *io = alr_process_io(command->process, out ? ALR_PROCESS_STDOUT : ALR_PROCESS_STDERR);
        const enum alr_io_status status =
            io == NULL ? ALR_IO_CLOSED : alr_io_read(io, output->data, sizeof output->data, &output->size);
        output->ended = status == ALR_IO_CLOSED;
        output->empty = status == ALR_IO_WAIT;
        command->late_bytes += command->ended ? output->size : 0;
    }
    if (output->size == 0 ||
        alr_stream_send(stream, out ? ALR_RUN_STDOUT : ALR_RUN_STDERR, output->data, output->size) == 0) {
        return false;
    }
    output->size = 0;
    return true;
}

/* A program that the command started in the background can keep the output open. The command itself
 * ended, so do not wait for that program. */
static bool output_complete(const struct command *command)
{
    const bool time_over = alr_platform_now_ms() >= command->end_time + ALR_COMMAND_GRACE_MS;
    const bool enough = command->late_bytes >= ALR_COMMAND_GRACE_BYTES;
    for (size_t i = 0; i < OUTPUTS; i++) {
        const struct output *output = &command->outputs[i];
        if (output->size > 0 || !(output->ended || enough || (time_over && output->empty))) {
            return false;
        }
    }
    return true;
}

bool alr_run_step(struct alr_request *request)
{
    struct command *command = &commands[request->slot];
    if (!command->ended) {
        /* Before the reads: they then find all output that the command wrote. */
        const enum alr_process_state state = alr_process_state(command->process, &command->code);
        if (state == ALR_PROCESS_FAILED) {
            alr_request_finish(request, ALR_STATUS_FAILED, 0, alr_process_error(command->process));
            return true;
        }
        command->ended = state == ALR_PROCESS_ENDED;
        command->end_time = alr_platform_now_ms();
    }
    bool moved = move_input(request->stream, command);
    for (size_t i = 0; i < OUTPUTS; i++) {
        moved = move_output(request->stream, command, i) || moved;
    }
    if (command->ended && output_complete(command)) {
        command->complete = true;
        alr_request_finish(request, ALR_STATUS_OK, command->code, "");
        return true;
    }
    return moved;
}

void alr_run_stop(struct alr_request *request)
{
    struct command *command = &commands[request->slot];
    assert(command->link != NULL);
    if (!command->complete) {
        alr_process_kill(command->process);
    }
    alr_process_close(command->process);
    command->process = NULL;
    command->link = NULL;
}
