#include "target/holder.h"

#include <assert.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>

#include "access/identity.h"
#include "common/bytes.h"
#include "common/fields.h"
#include "common/program.h"
#include "common/run.h"
#include "link/local.h"
#include "platform/files.h"
#include "platform/io.h"
#include "platform/process.h"
#include "target/job_output.h"
#include "target/run_options.h"

/* An old connection can still be there when a new Target Tool connects. */
enum { LINKS = 2, STREAMS = 8, OUTPUTS = 2, NAME_AT = ALR_TLS_KEY_ID_BYTES + 1, INFO_BYTES = 1024, POSITION_BYTES = 16 };

/* A stream that runs. */
struct work {
    struct alr_stream *stream; /* NULL: this entry is free. */
    uint64_t sent; /* The last position that the other side knows. */
    struct alr_result result;
    uint16_t operation;
    bool close_input;
    bool finished;
};

struct holder {
    const char *folder;
    struct alr_io *listener;
    struct alr_process *process;
    bool started;
    bool ended; /* The command ended, but its last output is possibly not here. */
    bool stopped;
    bool complete;
    bool failed;
    char error[ALR_MAX_RESULT_TEXT_BYTES + 1];
    uint32_t code;
    uint64_t end_time;
    size_t late_bytes;
    bool output_closed[OUTPUTS];
    bool output_empty[OUTPUTS];
    struct alr_saved_writer writer;
    struct alr_fields info;
    uint8_t info_data[INFO_BYTES];
};

static struct holder holder;
static struct alr_local links[LINKS];
static struct alr_stream streams[STREAMS];
static struct work works[STREAMS];

static void finish(struct work *work, enum alr_status status, uint32_t code, const char *text)
{
    work->finished = true;
    work->result.status = (uint32_t)status;
    work->result.code = code;
    /* A text that is too long is cut. */
    (void)snprintf(work->result.text, sizeof work->result.text, "%s", text);
}

static void fail(const char *text)
{
    holder.failed = true;
    /* A text that is too long is cut. */
    (void)snprintf(holder.error, sizeof holder.error, "%s", text);
}

static bool write_fields(const char *name, const struct alr_fields *fields)
{
    char path[ALR_MAX_PATH_BYTES];
    return !fields->full && alr_path_join(holder.folder, name, path, sizeof path) &&
           alr_file_write(path, fields->data, fields->used);
}

/* The start. */

/* Adds a part of the command to the text for the list. */
static void add_text(char *text, size_t *used, const char *part)
{
    const size_t space = ALR_MAX_JOB_COMMAND_BYTES - *used;
    const size_t length = strlen(part);
    const size_t taken = length < space ? length : space;
    alr_copy(text + *used, part, taken);
    *used += taken;
}

/* The start of the command. A character of UTF-8 at the end is never cut. */
static void put_command(const struct alr_run_options *options)
{
    static const char cut[] = "...";
    char text[ALR_MAX_JOB_COMMAND_BYTES];
    size_t used = 0;
    if (options->process.command != NULL) {
        add_text(text, &used, options->process.command);
    }
    for (size_t i = 0; i < options->argument_count; i++) {
        add_text(text, &used, i == 0 ? "" : " ");
        add_text(text, &used, options->arguments[i]);
    }
    if (used == sizeof text) {
        used -= sizeof cut - 1;
        while (used > 0 && (alr_get_byte((const uint8_t *)text, used) & 0xC0U) == 0x80U) {
            used--;
        }
        add_text(text, &used, cut);
    }
    alr_fields_put(&holder.info, ALR_HOLDER_COMMAND, text, used);
}

static void start_command(struct work *work, const uint8_t *data, size_t size)
{
    static struct alr_run_options options;
    const size_t name_size = size < NAME_AT ? 0 : data[NAME_AT - 1];
    if (holder.process != NULL) {
        finish(work, ALR_STATUS_BAD_REQUEST, 0, "The Job runs already.");
        return;
    }
    if (size < NAME_AT + name_size ||
        !alr_run_options_read(&options, data + NAME_AT + name_size, size - NAME_AT - name_size)) {
        fail("The arguments of the request are wrong.");
        return;
    }
    holder.info = (struct alr_fields){.data = holder.info_data, .size = sizeof holder.info_data};
    alr_fields_put(&holder.info, ALR_HOLDER_CONTROLLER_ID, data, ALR_TLS_KEY_ID_BYTES);
    alr_fields_put(&holder.info, ALR_HOLDER_CONTROLLER_NAME, data + NAME_AT, name_size);
    alr_fields_put_number(&holder.info, ALR_HOLDER_START_TIME, (uint64_t)time(NULL));
    put_command(&options);
    holder.process = alr_process_start(&options.process);
    if (holder.process == NULL) {
        fail("The Target has no more resources.");
    }
}

static void start_work(struct work *work, struct alr_stream *stream)
{
    struct alr_chunk content;
    *work = (struct work){.stream = stream, .sent = UINT64_MAX};
    if (!alr_stream_peek(stream, &content) || content.size < sizeof(uint16_t)) {
        finish(work, ALR_STATUS_BAD_REQUEST, 0, "The request is empty.");
        return;
    }
    work->operation = alr_get_u16(content.data);
    const uint8_t *data = content.data + sizeof(uint16_t);
    const size_t size = content.size - sizeof(uint16_t);
    switch (work->operation) {
    case ALR_HOLDER_START:
        start_command(work, data, size);
        break;
    case ALR_HOLDER_INPUT:
        work->close_input = size > 0 && data[0] == ALR_HOLDER_INPUT_CLOSE;
        break;
    case ALR_HOLDER_STOP:
        if (holder.process != NULL && !holder.ended) {
            alr_process_kill(holder.process);
            holder.stopped = true;
        }
        finish(work, ALR_STATUS_OK, 0, "");
        break;
    case ALR_HOLDER_FOLLOW:
        break;
    default:
        finish(work, ALR_STATUS_UNKNOWN_OPERATION, 0, "The Job is from an older version of alr.");
        break;
    }
    alr_stream_consume(stream, content.size);
}

/* Streams that run. */

static bool send_position(struct work *work)
{
    uint8_t data[POSITION_BYTES];
    struct alr_fields fields = {.data = data, .size = sizeof data};
    if (!holder.started || work->sent == holder.writer.position) {
        return false;
    }
    alr_fields_put_number(&fields, ALR_HOLDER_POSITION, holder.writer.position);
    assert(!fields.full);
    if (alr_stream_send(work->stream, 0, fields.data, fields.used) == 0) {
        return false;
    }
    work->sent = holder.writer.position;
    return true;
}

static bool step_follow(struct work *work)
{
    if (holder.failed) {
        finish(work, ALR_STATUS_FAILED, 0, holder.error);
        return true;
    }
    if (send_position(work)) {
        return true;
    }
    if (holder.complete && work->sent == holder.writer.position) {
        finish(work, ALR_STATUS_OK, holder.code, "");
        return true;
    }
    return false;
}

static bool step_input(struct work *work)
{
    struct alr_chunk chunk;
    size_t done = 0;
    struct alr_io *io =
        holder.started && !holder.ended ? alr_process_io(holder.process, ALR_PROCESS_STDIN) : NULL;
    if (alr_stream_peek(work->stream, &chunk)) {
        if (io == NULL) {
            finish(work, ALR_STATUS_FAILED, 0, "The Job does not read more input.");
            return true;
        }
        if (alr_io_write(io, chunk.data, chunk.size, &done) == ALR_IO_CLOSED) {
            alr_process_close_io(holder.process, ALR_PROCESS_STDIN);
            return true; /* The next step reports it. */
        }
        alr_stream_consume(work->stream, done);
        return done > 0;
    }
    /* The command can end when it has the last byte, before this process has the end of the stream. */
    if (!alr_stream_ended(work->stream) || (io != NULL && alr_io_flush(io) == ALR_IO_WAIT)) {
        return false;
    }
    if (work->close_input) {
        alr_process_close_io(holder.process, ALR_PROCESS_STDIN);
    }
    finish(work, ALR_STATUS_OK, 0, "");
    return true;
}

static bool step_work(struct work *work)
{
    if (!work->finished && alr_stream_canceled(work->stream)) {
        finish(work, ALR_STATUS_CANCELED, 0, "The request was canceled.");
    }
    if (!work->finished) {
        return work->operation == ALR_HOLDER_INPUT ? step_input(work) : step_follow(work);
    }
    if (!alr_stream_finish(work->stream, &work->result)) {
        return false;
    }
    work->stream = NULL;
    return true;
}

static bool accept_work(struct alr_link *link)
{
    bool accepted = false;
    for (size_t i = 0; i < STREAMS; i++) {
        if (works[i].stream != NULL) {
            continue;
        }
        struct alr_stream *stream = alr_stream_accept(link);
        if (stream == NULL) {
            break;
        }
        start_work(&works[i], stream);
        accepted = true;
    }
    return accepted;
}

static void drop_link(struct alr_local *local)
{
    for (size_t i = 0; i < STREAMS; i++) {
        if (works[i].stream != NULL && works[i].stream->link == &local->link) {
            works[i].stream = NULL;
        }
    }
    alr_local_close(local);
}

static bool step_links(void)
{
    bool moved = false;
    for (size_t i = 0; i < LINKS; i++) {
        if (links[i].io == NULL) {
            struct alr_io *io = alr_io_accept(holder.listener);
            if (io == NULL) {
                continue;
            }
            alr_local_open(&links[i], io, false, streams, STREAMS);
        }
        moved = alr_local_step(&links[i]) || moved;
        if (alr_local_failed(&links[i])) {
            drop_link(&links[i]);
            moved = true;
        } else {
            moved = accept_work(&links[i].link) || moved;
        }
    }
    for (size_t i = 0; i < STREAMS; i++) {
        moved = (works[i].stream != NULL && step_work(&works[i])) || moved;
    }
    return moved;
}

/* The command. */

static bool save_output(size_t index)
{
    static uint8_t data[ALR_BLOCK_BYTES];
    const bool out = index == 0;
    size_t size = 0;
    if (holder.output_closed[index]) {
        return false;
    }
    struct alr_io *io = alr_process_io(holder.process, out ? ALR_PROCESS_STDOUT : ALR_PROCESS_STDERR);
    const enum alr_io_status status = io == NULL ? ALR_IO_CLOSED : alr_io_read(io, data, sizeof data, &size);
    holder.output_closed[index] = status == ALR_IO_CLOSED;
    holder.output_empty[index] = status == ALR_IO_WAIT;
    if (status != ALR_IO_OK) {
        return false;
    }
    holder.late_bytes += holder.ended ? size : 0;
    alr_saved_add(&holder.writer, out ? ALR_RUN_STDOUT : ALR_RUN_STDERR, data, size);
    return true;
}

/* A program that the command started in the background can keep the output open. The command itself
 * ended, so do not wait for that program. */
static bool output_complete(void)
{
    const bool time_over = alr_platform_now_ms() >= holder.end_time + ALR_COMMAND_GRACE_MS;
    const bool enough = holder.late_bytes >= ALR_COMMAND_GRACE_BYTES;
    for (size_t i = 0; i < OUTPUTS; i++) {
        if (!holder.output_closed[i] && !enough && !(time_over && holder.output_empty[i])) {
            return false;
        }
    }
    return true;
}

static void complete(void)
{
    uint8_t data[INFO_BYTES];
    struct alr_fields fields = {.data = data, .size = sizeof data};
    alr_saved_close(&holder.writer);
    alr_fields_put_number(&fields, ALR_HOLDER_END_TIME, (uint64_t)time(NULL));
    alr_fields_put_number(&fields, ALR_HOLDER_CODE, holder.code);
    alr_fields_put_number(&fields, ALR_HOLDER_STOPPED, holder.stopped ? 1 : 0);
    alr_fields_put_number(&fields, ALR_HOLDER_POSITION, holder.writer.position);
    alr_fields_put_number(&fields, ALR_HOLDER_OUTPUT_FAILED, holder.writer.failed ? 1 : 0);
    /* If it fails, the Target Tool finds no result after the end of this process, and the Job is lost. */
    (void)write_fields(ALR_HOLDER_RESULT_FILE, &fields);
    holder.complete = true;
}

static bool check_start(enum alr_process_state state)
{
    if (state == ALR_PROCESS_FAILED) {
        fail(alr_process_error(holder.process));
        return true;
    }
    if (holder.started || state == ALR_PROCESS_STARTS) {
        return false;
    }
    if (!write_fields(ALR_HOLDER_INFO_FILE, &holder.info)) {
        alr_process_kill(holder.process);
        fail("The Target cannot save the Job. Its disk is possibly full.");
        return true;
    }
    holder.started = true;
    return true;
}

static bool step_command(void)
{
    if (holder.process == NULL || holder.failed || holder.complete) {
        return false;
    }
    bool moved = false;
    if (!holder.ended) {
        /* Before the reads: they then find all output that the command wrote. */
        const enum alr_process_state state = alr_process_state(holder.process, &holder.code);
        moved = check_start(state);
        if (holder.failed || !holder.started) {
            return moved;
        }
        holder.ended = state == ALR_PROCESS_ENDED;
        holder.end_time = alr_platform_now_ms();
    }
    for (size_t i = 0; i < OUTPUTS; i++) {
        moved = save_output(i) || moved;
    }
    if (holder.ended && output_complete()) {
        complete();
        moved = true;
    }
    return moved;
}

static bool connected(void)
{
    bool found = false;
    for (size_t i = 0; i < LINKS; i++) {
        found = found || links[i].io != NULL;
    }
    return found;
}

static void serve(void)
{
    uint64_t last = alr_platform_now_ms() + ALR_HOLDER_START_MS;
    bool ends = false;
    /* The main event loop. Each pass has a limit. */
    for (;;) {
        const uint64_t now = alr_platform_now_ms();
        bool moved = step_links();
        moved = step_command() || moved;
        if (!ends && (holder.complete || holder.failed)) {
            ends = true;
            last = now + ALR_CLOSE_MS;
        }
        /* The Target Tool did not send a START in time, or it does not close the connection. */
        if ((ends || holder.process == NULL) && now >= last) {
            return;
        }
        /* The Target Tool closes the connection when it has all results. */
        if (ends && !connected()) {
            return;
        }
        alr_io_wait(moved ? 0 : ALR_LOOP_MS);
    }
}

static bool write_endpoint(const char *endpoint)
{
    char path[ALR_MAX_PATH_BYTES];
    return alr_path_join(holder.folder, ALR_HOLDER_ENDPOINT_FILE, path, sizeof path) &&
           alr_file_write(path, (const uint8_t *)endpoint, strlen(endpoint)) &&
           printf("%s\n", endpoint) > 0 && fflush(stdout) == 0;
}

int alr_holder_run(const char *folder)
{
    char path[ALR_MAX_PATH_BYTES];
    char endpoint[ALR_MAX_PATH_BYTES];
    struct alr_lock lock;
    holder.folder = folder;
    holder.writer.folder = folder;
    if (!alr_path_join(folder, ALR_HOLDER_LOCK_FILE, path, sizeof path) ||
        !alr_file_lock(path, ALR_CLOSE_MS, &lock) || !alr_io_start_small()) {
        return ALR_EXIT_ERROR;
    }
    holder.listener = alr_io_listen_local(folder, endpoint, sizeof endpoint);
    if (holder.listener == NULL || !write_endpoint(endpoint)) {
        return ALR_EXIT_ERROR;
    }
    serve();
    for (size_t i = 0; i < LINKS; i++) {
        if (links[i].io != NULL) {
            drop_link(&links[i]);
        }
    }
    if (holder.process != NULL) {
        alr_process_close(holder.process); /* Background programs continue, as after "alr run". */
    }
    alr_io_stop();
    alr_file_unlock(&lock);
    return EXIT_SUCCESS;
}
