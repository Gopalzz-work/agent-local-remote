#include <assert.h>
#include <stdio.h>
#include <string.h>

#include "common/bytes.h"
#include "common/fields.h"
#include "common/job.h"
#include "common/run.h"
#include "platform/platform.h"
#include "target/commands.h"
#include "target/operations_list.h"
#include "target/run_options.h"
#include "target/server.h"

/* Runs a command. The packets are in common/run.h. */

enum { RECORD_BYTES = 64, MS_IN_SECOND = 1000, NAME_AT = ALR_TLS_KEY_ID_BYTES + 1 };

struct run {
    const struct alr_link *link; /* NULL: this entry is free. */
    struct alr_command *command;
    bool runs;
    bool input_ended;
    bool kept; /* The Target Tool asked for the change to a Job. */
    bool told[ALR_JOB_HAS_INPUT + 1]; /* The Controller knows this reason. See enum alr_job_refusal. */
    uint32_t limit_seconds;
    uint64_t change_time;
    uint64_t input_time; /* The last time that input came. */
};

static struct run commands[ALR_MAX_REQUESTS];

static bool limit_reached(const struct alr_link *link)
{
    size_t count = 0;
    for (size_t i = 0; i < ALR_MAX_REQUESTS; i++) {
        count += commands[i].link == link ? 1U : 0U;
    }
    return count >= ALR_MAX_COMMANDS_PER_CONTROLLER;
}

/* The request for the holder: the Controller, then the fields. Returns 0 if it is too long. */
static size_t build_request(const struct alr_link *link, const char *name, const uint8_t *fields, size_t size,
                            uint8_t request[ALR_BLOCK_BYTES])
{
    const size_t length = name == NULL ? 0 : strlen(name);
    if (length >= ALR_MAX_ADDRESS_BYTES || size > ALR_BLOCK_BYTES - NAME_AT - length ||
        !alr_server_controller(link, request)) {
        return 0;
    }
    request[NAME_AT - 1] = (uint8_t)length;
    alr_copy(request + NAME_AT, name == NULL ? "" : name, length);
    alr_copy(request + NAME_AT + length, fields, size);
    return NAME_AT + length + size;
}

bool alr_run_start(struct alr_request *request, const uint8_t *arguments, size_t size)
{
    static struct alr_run_options options;
    static uint8_t content[ALR_BLOCK_BYTES];
    const char *error = "";
    if (!alr_run_options_read(&options, arguments, size)) {
        return false;
    }
    /* The Broker of a Controller has one connection. */
    _Static_assert(ALR_MAX_COMMANDS_PER_CONTROLLER == 16U, "Change the text below too.");
    if (limit_reached(request->stream->link)) {
        alr_request_finish(request, ALR_STATUS_TOO_MANY, 0,
                           "16 commands of this Controller run on the Target. Wait until one ends.");
        return false;
    }
    const size_t length = build_request(request->stream->link, options.controller, arguments, size, content);
    if (length == 0) {
        alr_request_finish(request, ALR_STATUS_FAILED, 0, "The command is too long.");
        return false;
    }
    struct alr_command *command = alr_command_start(content, length, &error);
    if (command == NULL) {
        alr_request_finish(request, ALR_STATUS_TOO_MANY, 0, error);
        return false;
    }
    struct run *run = &commands[request->slot];
    assert(run->link == NULL);
    *run = (struct run){.link = request->stream->link,
                        .command = command,
                        .limit_seconds = options.limit_seconds == 0 ? ALR_COMMAND_TO_JOB_SECONDS : options.limit_seconds};
    return true;
}

static bool move_input(struct alr_stream *from, struct alr_stream *to, struct run *run, uint64_t now)
{
    struct alr_chunk chunk;
    if (alr_stream_peek(from, &chunk)) {
        const size_t done = alr_stream_send(to, 0, chunk.data, chunk.size);
        alr_stream_consume(from, done);
        run->input_time = now;
        return done > 0;
    }
    if (!run->input_ended && alr_stream_ended(from)) {
        run->input_ended = alr_stream_end(to);
        return run->input_ended;
    }
    return false;
}

static bool move_output(struct alr_stream *from, struct alr_stream *to)
{
    struct alr_chunk chunk;
    if (!alr_stream_peek(from, &chunk) || chunk.channel == 0) {
        return false;
    }
    const size_t done = alr_stream_send(to, chunk.channel, chunk.data, chunk.size);
    alr_stream_consume(from, done);
    return done > 0;
}

/* Tells the Controller that the command is a Job now. */
static bool finish_as_job(struct alr_request *request, const struct run *run)
{
    uint8_t bytes[RECORD_BYTES];
    char text[ALR_MAX_RESULT_TEXT_BYTES];
    struct alr_fields record = {.data = bytes, .size = sizeof bytes};
    const uint32_t number = alr_command_number(run->command);
    alr_fields_put_number(&record, ALR_JOB_NUMBER, number);
    alr_fields_put_number(&record, ALR_JOB_STATE, ALR_JOB_RUNS);
    alr_fields_put_number(&record, ALR_JOB_POSITION, alr_command_position(run->command));
    assert(!record.full);
    if (alr_stream_send(request->stream, ALR_JOB_RECORD, record.data, record.used) == 0) {
        return false;
    }
    /* It always fits. */
    (void)snprintf(text, sizeof text, "The command still runs after %lu s. It is now Job %lu.%s",
                   (unsigned long)run->limit_seconds, (unsigned long)number,
                   run->input_ended ? "" : " Its input is still open.");
    alr_request_finish(request, ALR_STATUS_BECAME_JOB, number, text);
    return true;
}

/* Tells the Controller why the command does not become a Job. */
static void tell(struct alr_stream *stream, struct run *run, enum alr_job_refusal reason)
{
    uint8_t bytes[RECORD_BYTES];
    struct alr_fields record = {.data = bytes, .size = sizeof bytes};
    if (!run->told[reason]) {
        alr_fields_put_number(&record, ALR_JOB_NOT_POSSIBLE, (uint64_t)reason);
        assert(!record.full);
        /* Without space, the next step tries it again. */
        run->told[reason] = alr_stream_send(stream, ALR_JOB_RECORD, record.data, record.used) > 0;
    }
}

/* Input that is on the way would be lost at the change, so the change waits for it. */
static void change_to_job(struct alr_stream *stream, struct run *run, uint64_t now)
{
    const bool quiet = run->input_ended || now >= run->input_time + ALR_INPUT_QUIET_MS;
    if (run->kept || now < run->change_time) {
        return;
    }
    if (quiet) {
        run->kept = alr_command_keep(run->command); /* Without a place, the next step tries it again. */
        if (!run->kept) {
            tell(stream, run, ALR_JOB_NO_PLACE);
        }
    } else if (now >= run->change_time + ALR_INPUT_QUIET_MS) {
        /* Usually the input ends before this, and a message has no use. */
        tell(stream, run, ALR_JOB_HAS_INPUT);
    }
}

bool alr_run_step(struct alr_request *request)
{
    struct run *run = &commands[request->slot];
    const uint64_t now = alr_platform_now_ms();
    switch (alr_command_phase(run->command)) {
    case ALR_COMMAND_RUNS:
        break;
    case ALR_COMMAND_ENDED:
        alr_request_finish(request, ALR_STATUS_OK, alr_command_code(run->command), "");
        return true;
    case ALR_COMMAND_JOB:
        return finish_as_job(request, run);
    case ALR_COMMAND_FAILED:
        alr_request_finish(request, ALR_STATUS_FAILED, 0, alr_command_error(run->command));
        return true;
    case ALR_COMMAND_STARTS:
    case ALR_COMMAND_FREE:
    default:
        return false;
    }
    if (!run->runs) {
        run->runs = true;
        run->change_time = now + ((uint64_t)run->limit_seconds * MS_IN_SECOND);
        run->input_time = now;
    }
    struct alr_stream *stream = alr_command_stream(run->command);
    bool moved = !alr_command_keeps(run->command) && move_input(request->stream, stream, run, now);
    moved = move_output(stream, request->stream) || moved;
    change_to_job(request->stream, run, now);
    return moved;
}

void alr_run_stop(struct alr_request *request)
{
    struct run *run = &commands[request->slot];
    assert(run->link != NULL);
    alr_command_leave(run->command);
    *run = (struct run){.link = NULL};
}
