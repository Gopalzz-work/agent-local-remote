#include "platform/memory.h"
#include "target/jobs.h"

#include <assert.h>
#include <stdio.h>
#include <string.h>

#include "common/bytes.h"
#include "common/fields.h"
#include "link/local.h"
#include "platform/files.h"
#include "platform/io.h"
#include "platform/platform.h"
#include "platform/store.h"
#include "target/holder.h"
#include "target/holder_start.h"
#include "target/job_output.h"

/* The streams to one holder: its state, a stop, and the input. */
enum { CHANNEL_STREAMS = 3, INFO_BYTES = 1024, JOBS = ALR_MAX_JOBS_PER_TARGET + ALR_MAX_ENDED_JOBS };
/* The folders of normal commands are there too, after an end with no warning. */
enum { FOUND = (2 * JOBS) + ALR_MAX_REQUESTS };

/* The connection to one holder. */
struct alr_holder_link {
    struct alr_holder_start start;
    uint64_t deadline; /* For the start. */
    uint64_t next_try; /* For a new connection. */
    struct alr_stream *state;
    struct alr_stream *stop;
    struct alr_stream *input;
    const void *input_owner;
    size_t request_size;    /* The first request, until it is sent. */
    struct alr_local local; /* No connection if its io is NULL. */
    struct alr_stream streams[CHANNEL_STREAMS];
    bool used;
    bool stop_due;
    uint8_t request[ALR_BLOCK_BYTES];
};

static struct alr_job jobs[JOBS];
static struct alr_holder_link *channels; /* ALR_MAX_JOBS_PER_TARGET entries. */
static char jobs_folder[ALR_MAX_PATH_BYTES];
static uint32_t last_number;

/* The files of a Job. */

static bool read_fields(const struct alr_job *job, const char *name, uint8_t *data, size_t *size)
{
    char path[ALR_MAX_PATH_BYTES];
    return alr_path_join(job->folder, name, path, sizeof path) &&
           alr_file_read(path, data, INFO_BYTES, size) == ALR_FILE_OK;
}

static bool read_info(struct alr_job *job)
{
    uint8_t data[INFO_BYTES];
    struct alr_field field;
    size_t size = 0;
    size_t at = 0;
    if (!read_fields(job, ALR_HOLDER_INFO_FILE, data, &size)) {
        return false;
    }
    while (alr_fields_next(data, size, &at, &field)) {
        if (field.tag == ALR_HOLDER_CONTROLLER_ID && field.size == sizeof job->controller) {
            alr_copy(job->controller, field.value, field.size);
        } else if (field.tag == ALR_HOLDER_CONTROLLER_NAME) {
            alr_field_text(&field, job->controller_name, sizeof job->controller_name);
        } else if (field.tag == ALR_HOLDER_COMMAND) {
            alr_field_text(&field, job->command, sizeof job->command);
        } else if (field.tag == ALR_HOLDER_START_TIME) {
            job->start_time = alr_field_number(&field);
        }
    }
    return true;
}

static bool read_result(struct alr_job *job)
{
    uint8_t data[INFO_BYTES];
    struct alr_field field;
    size_t size = 0;
    size_t at = 0;
    if (!read_fields(job, ALR_HOLDER_RESULT_FILE, data, &size)) {
        return false;
    }
    while (alr_fields_next(data, size, &at, &field)) {
        const uint64_t number = alr_field_number(&field);
        if (field.tag == ALR_HOLDER_END_TIME) {
            job->end_time = number;
        } else if (field.tag == ALR_HOLDER_CODE) {
            job->code = (uint32_t)number;
        } else if (field.tag == ALR_HOLDER_STOPPED) {
            job->stopped = number != 0;
        } else if (field.tag == ALR_HOLDER_POSITION) {
            job->end = number;
        } else if (field.tag == ALR_HOLDER_OUTPUT_FAILED) {
            job->output_failed = number != 0;
        }
    }
    job->end_known = true;
    job->phase = ALR_PHASE_COMPLETE;
    return true;
}

static bool holder_runs(const struct alr_job *job)
{
    char path[ALR_MAX_PATH_BYTES];
    struct alr_lock lock;
    if (!alr_path_join(job->folder, ALR_HOLDER_LOCK_FILE, path, sizeof path)) {
        return false;
    }
    if (!alr_file_lock(path, 0, &lock)) {
        return true;
    }
    alr_file_unlock(&lock);
    return false;
}

/* The connections. */

static struct alr_holder_link *new_channel(void)
{
    for (size_t i = 0; i < ALR_MAX_JOBS_PER_TARGET; i++) {
        struct alr_holder_link *channel = &channels[i];
        if (!channel->used) {
            channel->used = true;
            channel->start.report = NULL;
            channel->local.io = NULL;
            channel->deadline = alr_platform_now_ms() + ALR_HOLDER_START_MS;
            channel->next_try = 0;
            channel->state = NULL;
            channel->stop = NULL;
            channel->stop_due = false;
            channel->input = NULL;
            channel->input_owner = NULL;
            channel->request_size = 0;
            return channel;
        }
    }
    return NULL;
}

/* The streams are not valid after it. */
static void disconnect(struct alr_holder_link *channel)
{
    if (channel->local.io != NULL) {
        alr_local_close(&channel->local);
    }
    channel->state = NULL;
    channel->stop = NULL;
    channel->input = NULL;
}

static void free_channel(struct alr_job *job)
{
    struct alr_holder_link *channel = job->channel;
    disconnect(channel);
    alr_holder_start_stop(&channel->start);
    channel->used = false;
    job->channel = NULL;
}

static void not_started(struct alr_job *job, const char *text)
{
    free_channel(job);
    job->phase = ALR_PHASE_NOT_STARTED;
    /* A text that is too long is cut. */
    (void)snprintf(job->error, sizeof job->error, "%s", text);
}

static void open_link(struct alr_holder_link *channel, struct alr_io *io)
{
    alr_local_open(&channel->local, io, true, channel->streams, CHANNEL_STREAMS);
}

static bool step_start(struct alr_job *job)
{
    struct alr_io *io = NULL;
    const char *error = NULL;
    const bool moved = alr_holder_start_step(&job->channel->start, &io, &error);
    if (error != NULL) {
        not_started(job, error);
    } else if (io != NULL) {
        open_link(job->channel, io);
    }
    return moved;
}

static void send_first(struct alr_job *job)
{
    static uint8_t content[ALR_BLOCK_BYTES];
    struct alr_holder_link *channel = job->channel;
    const bool start = job->phase == ALR_PHASE_STARTS;
    alr_put_u16(content, start ? ALR_HOLDER_START : ALR_HOLDER_FOLLOW);
    alr_copy(content + sizeof(uint16_t), channel->request, start ? channel->request_size : 0);
    channel->state = alr_stream_open(&channel->local.link, content,
                                     sizeof(uint16_t) + (start ? channel->request_size : 0));
}

/* The state of the Job. */

/* There is no connection. Finds out if the Job is over. */
static void settle(struct alr_job *job)
{
    /* The holder writes the result before it ends, so read the file again after the check. */
    if (!read_result(job)) {
        if (holder_runs(job)) {
            return;
        }
        if (!read_result(job)) {
            job->phase = ALR_PHASE_LOST;
            job->end = alr_saved_find_end(job->folder);
            job->end_known = true;
        }
    }
    free_channel(job);
}

static bool reconnect(struct alr_job *job, uint64_t now)
{
    char path[ALR_MAX_PATH_BYTES];
    char endpoint[ALR_MAX_PATH_BYTES];
    size_t size = 0;
    if (now < job->channel->next_try) {
        return false;
    }
    job->channel->next_try = now + ALR_HOLDER_RETRY_MS;
    settle(job);
    if (job->phase != ALR_PHASE_RUNS) {
        return true;
    }
    if (!alr_path_join(job->folder, ALR_HOLDER_ENDPOINT_FILE, path, sizeof path) ||
        alr_file_read(path, (uint8_t *)endpoint, sizeof endpoint - 1, &size) != ALR_FILE_OK) {
        return false;
    }
    endpoint[size] = '\0';
    struct alr_io *io = alr_io_connect_local(endpoint);
    if (io != NULL) {
        open_link(job->channel, io);
    }
    return io != NULL;
}

static bool read_position(struct alr_job *job)
{
    struct alr_chunk chunk;
    struct alr_field field;
    size_t at = 0;
    if (!alr_stream_peek(job->channel->state, &chunk)) {
        return false;
    }
    while (alr_fields_next(chunk.data, chunk.size, &at, &field)) {
        if (field.tag == ALR_HOLDER_POSITION) {
            job->end = alr_field_number(&field);
            job->end_known = true;
        }
    }
    alr_stream_consume(job->channel->state, chunk.size);
    if (job->phase == ALR_PHASE_STARTS) {
        job->phase = ALR_PHASE_RUNS;
        (void)read_info(job); /* Without it, only the list has less information. */
    }
    return true;
}

static bool step_state(struct alr_job *job)
{
    struct alr_holder_link *channel = job->channel;
    if (read_position(job)) {
        return true;
    }
    const struct alr_result *result = alr_stream_result(channel->state);
    if (result == NULL) {
        return false;
    }
    if (job->phase == ALR_PHASE_STARTS) {
        not_started(job, result->text);
        return true;
    }
    if (channel->input != NULL && !alr_local_failed(&channel->local)) {
        return false; /* Its owner must read the result first. */
    }
    disconnect(channel);
    channel->next_try = 0;
    return true;
}

static bool step_stop(struct alr_holder_link *channel)
{
    static const uint8_t content[] = {0, ALR_HOLDER_STOP};
    if (channel->stop == NULL && channel->stop_due) {
        channel->stop = alr_stream_open(&channel->local.link, content, sizeof content);
        return channel->stop != NULL;
    }
    if (channel->stop != NULL && alr_stream_result(channel->stop) != NULL) {
        alr_stream_release(channel->stop);
        channel->stop = NULL;
        channel->stop_due = false;
        return true;
    }
    return false;
}

static bool step_running(struct alr_job *job, uint64_t now)
{
    struct alr_holder_link *channel = job->channel;
    /* After the first request, the holder can start the command at each moment. So do not leave it then. */
    if (job->phase == ALR_PHASE_STARTS && channel->state == NULL && now >= channel->deadline) {
        not_started(job, "The process of the Job did not start in time.");
        return true;
    }
    if (channel->start.report != NULL) {
        return step_start(job);
    }
    if (channel->local.io == NULL) {
        return reconnect(job, now);
    }
    bool moved = alr_local_step(&channel->local);
    /* The last result and the end of the connection can come together, so look at the result first. */
    if (channel->state != NULL && step_state(job)) {
        return true;
    }
    if (alr_local_failed(&channel->local)) {
        if (job->phase == ALR_PHASE_STARTS) {
            not_started(job, "The process of the Job ended.");
        } else {
            disconnect(channel);
        }
        return true;
    }
    if (channel->state == NULL) {
        send_first(job);
        return channel->state != NULL || moved;
    }
    return (job->phase == ALR_PHASE_RUNS && step_stop(channel)) || moved;
}

/* The list. */

static struct alr_job *free_entry(void)
{
    for (size_t i = 0; i < JOBS; i++) {
        if (jobs[i].phase == ALR_PHASE_FREE) {
            return &jobs[i];
        }
    }
    return NULL;
}

static bool folder_of(uint32_t number, char *path, size_t size)
{
    char name[sizeof "4294967295"];
    const int length = snprintf(name, sizeof name, "%lu", (unsigned long)number);
    return length > 0 && (size_t)length < sizeof name && alr_path_join(jobs_folder, name, path, size);
}

static bool set_folder(struct alr_job *job, uint32_t number)
{
    *job = (struct alr_job){.number = number};
    return folder_of(number, job->folder, sizeof job->folder);
}

bool alr_job_new_folder(uint32_t *number, char *path, size_t size)
{
    last_number++;
    *number = last_number;
    return folder_of(last_number, path, size) && alr_folder_create(path);
}

/* Deletes the oldest Job that ended, if there are too many. */
static void delete_oldest(void)
{
    struct alr_job *oldest = NULL;
    size_t count = 0;
    for (size_t i = 0; i < JOBS; i++) {
        if (!alr_job_over(&jobs[i])) {
            continue;
        }
        count++;
        if (jobs[i].users == 0 && (oldest == NULL || jobs[i].number < oldest->number)) {
            oldest = &jobs[i];
        }
    }
    /* If a file is in use, the next start or the next Target Tool tries it again. */
    if (count > ALR_MAX_ENDED_JOBS && oldest != NULL && alr_store_remove(oldest->folder)) {
        *oldest = (struct alr_job){.phase = ALR_PHASE_FREE};
    }
}

static void load(uint32_t number)
{
    struct alr_job *job = free_entry();
    last_number = number > last_number ? number : last_number;
    if (job == NULL || !set_folder(job, number)) {
        return;
    }
    if (!read_info(job)) {
        /* The start of this Job did not end. Its holder can still wait for a request. */
        if (!holder_runs(job)) {
            (void)alr_store_remove(job->folder); /* The next Target Tool tries it again. */
        }
        *job = (struct alr_job){.phase = ALR_PHASE_FREE};
        return;
    }
    job->phase = ALR_PHASE_RUNS;
    if (read_result(job)) {
        return;
    }
    job->channel = new_channel();
    if (job->channel == NULL) {
        *job = (struct alr_job){.phase = ALR_PHASE_FREE};
    }
}

bool alr_jobs_open(const char *state_folder)
{
    static uint32_t numbers[FOUND];
    channels = alr_start_memory(ALR_MAX_JOBS_PER_TARGET, sizeof *channels);
    if (channels == NULL || !alr_path_join(state_folder, "jobs", jobs_folder, sizeof jobs_folder) ||
        !alr_folder_create(jobs_folder)) {
        return false;
    }
    const size_t count = alr_store_numbers(jobs_folder, numbers, FOUND);
    for (size_t i = 0; i < count; i++) {
        load(numbers[i]);
    }
    return true;
}

bool alr_jobs_step(void)
{
    const uint64_t now = alr_platform_now_ms();
    bool moved = false;
    for (size_t i = 0; i < JOBS; i++) {
        struct alr_job *job = &jobs[i];
        if (job->channel != NULL && job->phase != ALR_PHASE_RESERVED) {
            moved = step_running(job, now) || moved;
        }
        /* The holder can use its folder for a moment after the error. Then the next pass deletes it. */
        if (job->phase == ALR_PHASE_NOT_STARTED && job->users == 0 && alr_store_remove(job->folder)) {
            *job = (struct alr_job){.phase = ALR_PHASE_FREE};
        }
    }
    delete_oldest();
    return moved;
}

/* For the requests. */

struct alr_job *alr_job_start(const uint8_t *request, size_t size, const char **error)
{
    _Static_assert(ALR_MAX_JOBS_PER_TARGET == 32U, "Change the text below too.");
    struct alr_job *job = free_entry();
    if (size > ALR_BLOCK_BYTES - sizeof(uint16_t)) {
        *error = "The command is too long.";
        return NULL;
    }
    struct alr_holder_link *channel = job == NULL ? NULL : new_channel();
    if (channel == NULL) {
        *error = "32 Jobs run on the Target. Stop one, or wait until one ends.";
        return NULL;
    }
    alr_copy(channel->request, request, size);
    channel->request_size = size;
    uint32_t number = 0;
    char folder[ALR_MAX_PATH_BYTES];
    const bool good = alr_job_new_folder(&number, folder, sizeof folder) && set_folder(job, number);
    job->channel = channel;
    job->phase = ALR_PHASE_STARTS;
    job->users = 1;
    alr_copy(job->controller, request, size < sizeof job->controller ? 0 : sizeof job->controller);
    if (!good || !alr_holder_start(&channel->start, job->folder)) {
        not_started(job, "The Target cannot start a process for the Job.");
    }
    return job;
}

/* For the normal commands. */

struct alr_job *alr_job_reserve(uint32_t number, const uint8_t controller[ALR_TLS_KEY_ID_BYTES])
{
    struct alr_job *job = free_entry();
    struct alr_holder_link *channel = job == NULL ? NULL : new_channel();
    if (channel == NULL) {
        return NULL;
    }
    (void)set_folder(job, number); /* The folder exists, so its path is short enough. */
    job->channel = channel;
    job->phase = ALR_PHASE_RESERVED;
    alr_copy(job->controller, controller, sizeof job->controller);
    return job;
}

void alr_job_release(struct alr_job *job)
{
    assert(job->phase == ALR_PHASE_RESERVED);
    free_channel(job);
    *job = (struct alr_job){.phase = ALR_PHASE_FREE};
}

bool alr_job_adopt(struct alr_job *job, uint64_t end)
{
    assert(job->phase == ALR_PHASE_RESERVED);
    if (!read_info(job)) {
        return false;
    }
    /* The next step connects to the holder, as after a restart of the Target Tool. */
    job->phase = ALR_PHASE_RUNS;
    job->end = end;
    job->end_known = true;
    return true;
}

static bool visible(const struct alr_job *job)
{
    return job->phase == ALR_PHASE_RUNS || alr_job_over(job);
}

static bool active(const struct alr_job *job)
{
    return job->phase == ALR_PHASE_RESERVED || job->phase == ALR_PHASE_STARTS || job->phase == ALR_PHASE_RUNS;
}

struct alr_job *alr_job_find(uint32_t number)
{
    for (size_t i = 0; i < JOBS; i++) {
        if (visible(&jobs[i]) && jobs[i].number == number) {
            return &jobs[i];
        }
    }
    return NULL;
}

static struct alr_job *next_job(uint32_t number, bool (*accepts)(const struct alr_job *job))
{
    struct alr_job *next = NULL;
    for (size_t i = 0; i < JOBS; i++) {
        if (accepts(&jobs[i]) && jobs[i].number > number && (next == NULL || jobs[i].number < next->number)) {
            next = &jobs[i];
        }
    }
    return next;
}

struct alr_job *alr_job_after(uint32_t number)
{
    return next_job(number, visible);
}

struct alr_job *alr_job_active_after(uint32_t number)
{
    return next_job(number, active);
}

bool alr_job_controller_known(const struct alr_job *job)
{
    static const uint8_t nobody[ALR_TLS_KEY_ID_BYTES] = {0}; /* No key has this ID. */
    return memcmp(job->controller, nobody, sizeof nobody) != 0;
}

void alr_job_join(struct alr_job *job)
{
    job->users++;
}

void alr_job_leave(struct alr_job *job)
{
    assert(job->users > 0);
    job->users--;
}

bool alr_job_over(const struct alr_job *job)
{
    return job->phase == ALR_PHASE_COMPLETE || job->phase == ALR_PHASE_LOST;
}

void alr_job_stop(struct alr_job *job)
{
    if (job->channel != NULL) {
        job->channel->stop_due = true;
    }
}

struct alr_stream *alr_job_take_input(struct alr_job *job, const void *owner, bool close_after)
{
    struct alr_holder_link *channel = job->channel;
    const uint8_t content[] = {0, ALR_HOLDER_INPUT, close_after ? ALR_HOLDER_INPUT_CLOSE : 0};
    if (channel == NULL || channel->local.io == NULL || channel->input != NULL) {
        return NULL;
    }
    channel->input = alr_stream_open(&channel->local.link, content, sizeof content);
    channel->input_owner = channel->input == NULL ? NULL : owner;
    return channel->input;
}

struct alr_stream *alr_job_input(const struct alr_job *job, const void *owner)
{
    return job->channel != NULL && job->channel->input_owner == owner ? job->channel->input : NULL;
}

void alr_job_release_input(struct alr_job *job, const void *owner)
{
    struct alr_stream *input = alr_job_input(job, owner);
    if (input != NULL) {
        alr_stream_release(input);
        job->channel->input = NULL;
    }
}
