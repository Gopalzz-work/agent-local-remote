#include <assert.h>
#include <stdio.h>
#include <string.h>
#include <time.h>

#include "common/bytes.h"
#include "common/fields.h"
#include "common/job.h"
#include "platform/platform.h"
#include "target/job_output.h"
#include "target/jobs.h"
#include "target/operations_list.h"
#include "target/run_options.h"
#include "target/server.h"

/* The operations for Jobs. The packets are in common/job.h. */

enum { NUMBER_BYTES = 4, FLAGS_AT = 4, POSITION_AT = 5, READ_BYTES = 13, SEND_BYTES = 5, WAIT_BYTES = 8 };
enum { RECORD_BYTES = 1024, TEXT_BYTES = 128, GAP_BYTES = 8 };

struct job_request {
    struct alr_job *job; /* NULL: LIST. */
    uint32_t number;     /* LIST: the last Job that was sent. */
    bool follow;
    bool close_input;
    bool input_open;
    bool input_ended;
    bool end_known;
    uint64_t position;
    uint64_t end; /* Without <follow>: where the read ends. */
    uint64_t deadline; /* 0: none. */
};

static struct job_request job_requests[ALR_MAX_REQUESTS];

static struct job_request *data_of(const struct alr_request *request)
{
    return &job_requests[request->slot];
}

/* Finds the Job for an operation that needs one. False: the request is finished. */
static bool join(struct alr_request *request, const uint8_t *arguments)
{
    char text[TEXT_BYTES];
    const uint32_t number = alr_get_u32(arguments);
    struct alr_job *job = alr_job_find(number);
    if (job == NULL) {
        (void)snprintf(text, sizeof text, "The Target has no Job %lu.", (unsigned long)number); /* It fits. */
        alr_request_finish(request, ALR_STATUS_FAILED, 0, text);
        return false;
    }
    alr_job_join(job);
    *data_of(request) = (struct job_request){.job = job};
    return true;
}

void alr_job_op_stop(struct alr_request *request)
{
    struct job_request *data = data_of(request);
    if (data->job != NULL) {
        alr_job_release_input(data->job, request);
        alr_job_leave(data->job);
        data->job = NULL;
    }
}

/* The record. */

static uint64_t seconds_of(const struct alr_job *job)
{
    const uint64_t end = alr_job_over(job) ? job->end_time : (uint64_t)time(NULL);
    return end > job->start_time ? end - job->start_time : 0; /* Somebody can change the clock. */
}

static enum alr_job_state state_of(const struct alr_job *job)
{
    if (job->phase == ALR_PHASE_LOST) {
        return ALR_JOB_LOST;
    }
    if (!alr_job_over(job)) {
        return ALR_JOB_RUNS;
    }
    return job->stopped ? ALR_JOB_STOPPED : ALR_JOB_ENDED;
}

/* Returns false if there is no space now. */
static bool send_record(struct alr_request *request, const struct alr_job *job, const uint64_t *position)
{
    uint8_t bytes[RECORD_BYTES];
    uint8_t own[ALR_TLS_KEY_ID_BYTES];
    struct alr_fields record = {.data = bytes, .size = sizeof bytes};
    const bool is_own = alr_server_controller(request->stream->link, own) &&
                        memcmp(own, job->controller, sizeof own) == 0;
    alr_fields_put_number(&record, ALR_JOB_NUMBER, job->number);
    alr_fields_put_number(&record, ALR_JOB_STATE, (uint64_t)state_of(job));
    alr_fields_put_number(&record, ALR_JOB_CODE, job->code);
    alr_fields_put_number(&record, ALR_JOB_SECONDS, seconds_of(job));
    alr_fields_put_text(&record, ALR_JOB_COMMAND, job->command);
    if (alr_job_controller_known(job)) {
        alr_fields_put_text(&record, ALR_JOB_CONTROLLER_NAME, job->controller_name);
        alr_fields_put(&record, ALR_JOB_CONTROLLER_ID, job->controller, sizeof job->controller);
    }
    alr_fields_put_number(&record, ALR_JOB_OWN, is_own ? 1 : 0);
    alr_fields_put_number(&record, ALR_JOB_OUTPUT_FAILED, job->output_failed ? 1 : 0);
    if (position != NULL) {
        alr_fields_put_number(&record, ALR_JOB_POSITION, *position);
    }
    assert(!record.full);
    return alr_stream_send(request->stream, ALR_JOB_RECORD, record.data, record.used) > 0;
}

bool alr_job_send_record(struct alr_request *request, const struct alr_job *job)
{
    return send_record(request, job, NULL);
}

/* Sends the record and ends the request. */
static bool finish_with_record(struct alr_request *request, const uint64_t *position)
{
    const struct alr_job *job = data_of(request)->job;
    if (!send_record(request, job, position)) {
        return false;
    }
    alr_request_finish(request, ALR_STATUS_OK, job->code, "");
    return true;
}

/* START */

bool alr_job_start_start(struct alr_request *request, const uint8_t *arguments, size_t size)
{
    static struct alr_run_options options;
    static uint8_t first[ALR_BLOCK_BYTES];
    const char *error = "";
    const size_t name_size = size == 0 ? 0 : arguments[0];
    if (size < 1 + name_size || name_size >= ALR_MAX_ADDRESS_BYTES ||
        !alr_run_options_read(&options, arguments + 1 + name_size, size - 1 - name_size) ||
        options.limit_seconds != 0 || options.controller != NULL) {
        return false;
    }
    if (size > sizeof first - ALR_TLS_KEY_ID_BYTES || !alr_server_controller(request->stream->link, first)) {
        alr_request_finish(request, ALR_STATUS_FAILED, 0, "The command is too long.");
        return false;
    }
    alr_copy(first + ALR_TLS_KEY_ID_BYTES, arguments, size);
    struct alr_job *job = alr_job_start(first, ALR_TLS_KEY_ID_BYTES + size, &error);
    if (job == NULL) {
        alr_request_finish(request, ALR_STATUS_TOO_MANY, 0, error);
        return false;
    }
    *data_of(request) = (struct job_request){.job = job};
    return true;
}

bool alr_job_start_step(struct alr_request *request)
{
    const struct alr_job *job = data_of(request)->job;
    if (job->phase == ALR_PHASE_STARTS) {
        return false;
    }
    if (job->phase == ALR_PHASE_NOT_STARTED) {
        alr_request_finish(request, ALR_STATUS_FAILED, 0, job->error);
    } else {
        alr_request_finish(request, ALR_STATUS_OK, job->number, "");
    }
    return true;
}

/* LIST */

bool alr_job_list_start(struct alr_request *request, const uint8_t *arguments, size_t size)
{
    (void)arguments; /* There are none. */
    *data_of(request) = (struct job_request){.job = NULL};
    return size == 0;
}

bool alr_job_list_step(struct alr_request *request)
{
    struct job_request *data = data_of(request);
    const struct alr_job *job = alr_job_after(data->number);
    if (job == NULL) {
        alr_request_finish(request, ALR_STATUS_OK, 0, "");
        return true;
    }
    if (!send_record(request, job, NULL)) {
        return false;
    }
    data->number = job->number;
    return true;
}

/* READ */

bool alr_job_read_start(struct alr_request *request, const uint8_t *arguments, size_t size)
{
    if (size != READ_BYTES || (arguments[FLAGS_AT] & ~(unsigned int)ALR_JOB_READ_FOLLOW) != 0 ||
        !join(request, arguments)) {
        return false;
    }
    struct job_request *data = data_of(request);
    data->follow = arguments[FLAGS_AT] == ALR_JOB_READ_FOLLOW;
    data->position = alr_get_u64(arguments + POSITION_AT);
    return true;
}

static bool send_output(struct alr_request *request, const struct alr_saved_part *output)
{
    uint8_t missing[GAP_BYTES];
    if (output->size > 0) {
        return alr_stream_send(request->stream, output->channel, output->data, output->size) > 0;
    }
    alr_put_u64(missing, output->missing);
    return alr_stream_send(request->stream, ALR_JOB_GAP, missing, sizeof missing) > 0;
}

bool alr_job_read_step(struct alr_request *request)
{
    struct job_request *data = data_of(request);
    const struct alr_job *job = data->job;
    struct alr_saved_part output;
    if (!job->end_known) {
        return false;
    }
    if (!data->end_known || data->follow) {
        data->end = job->end;
        data->end_known = true;
    }
    /* Look at the end of the Job first. Then <data->end> is the end of all its output. */
    const bool over = alr_job_over(job);
    switch (alr_saved_read(job->folder, data->position, data->end, &output)) {
    case ALR_SAVED_DATA:
    case ALR_SAVED_GAP:
        if (!send_output(request, &output)) {
            return false;
        }
        data->position = output.next;
        return true;
    case ALR_SAVED_WRONG:
        /* A restart of the Target can damage the last record of a lost Job. */
        if (job->phase != ALR_PHASE_LOST) {
            alr_request_finish(request, ALR_STATUS_FAILED, 0, "The position is not correct.");
            return true;
        }
        break;
    case ALR_SAVED_END:
    default:
        break;
    }
    return (over || !data->follow) && finish_with_record(request, &data->position);
}

/* WAIT and STOP */

bool alr_job_wait_start(struct alr_request *request, const uint8_t *arguments, size_t size)
{
    if (size != WAIT_BYTES || !join(request, arguments)) {
        return false;
    }
    const uint32_t limit = alr_get_u32(arguments + NUMBER_BYTES);
    data_of(request)->deadline = limit == 0 ? 0 : alr_platform_now_ms() + limit;
    return true;
}

bool alr_job_wait_step(struct alr_request *request)
{
    char text[TEXT_BYTES];
    const struct job_request *data = data_of(request);
    if (alr_job_over(data->job)) {
        return finish_with_record(request, NULL);
    }
    if (data->deadline != 0 && alr_platform_now_ms() >= data->deadline) {
        (void)snprintf(text, sizeof text, "Job %lu still runs.", (unsigned long)data->job->number); /* It fits. */
        alr_request_finish(request, ALR_STATUS_FAILED, 0, text);
        return true;
    }
    return false;
}

bool alr_job_stop_start(struct alr_request *request, const uint8_t *arguments, size_t size)
{
    if (size != NUMBER_BYTES || !join(request, arguments)) {
        return false;
    }
    alr_job_stop(data_of(request)->job);
    return true;
}

/* SEND */

bool alr_job_send_start(struct alr_request *request, const uint8_t *arguments, size_t size)
{
    if (size != SEND_BYTES || (arguments[FLAGS_AT] & ~(unsigned int)ALR_JOB_SEND_CLOSE) != 0 ||
        !join(request, arguments)) {
        return false;
    }
    data_of(request)->close_input = arguments[FLAGS_AT] == ALR_JOB_SEND_CLOSE;
    return true;
}

static bool move_input(struct alr_stream *from, struct alr_stream *to, bool *ended)
{
    struct alr_chunk chunk;
    if (alr_stream_peek(from, &chunk)) {
        const size_t done = alr_stream_send(to, 0, chunk.data, chunk.size);
        alr_stream_consume(from, done);
        return done > 0;
    }
    if (!*ended && alr_stream_ended(from)) {
        *ended = alr_stream_end(to);
        return *ended;
    }
    return false;
}

bool alr_job_send_step(struct alr_request *request)
{
    struct job_request *data = data_of(request);
    struct alr_stream *input = alr_job_input(data->job, request);
    if (!data->input_open) {
        if (alr_job_over(data->job)) {
            alr_request_finish(request, ALR_STATUS_FAILED, 0, "The Job is over.");
            return true;
        }
        data->input_open = alr_job_take_input(data->job, request, data->close_input) != NULL;
        return data->input_open;
    }
    if (input == NULL) {
        alr_request_finish(request, ALR_STATUS_FAILED, 0, "The Job ended before it had all the input.");
        return true;
    }
    const struct alr_result *result = alr_stream_result(input);
    if (result != NULL) {
        alr_request_finish(request, (enum alr_status)result->status, 0, result->text);
        return true;
    }
    return move_input(request->stream, input, &data->input_ended);
}
