#include <assert.h>
#include <inttypes.h>
#include <stdio.h>
#include <string.h>

#include "common/bytes.h"
#include "common/system.h"
#include "platform/memory.h"
#include "platform/platform.h"
#include "platform/process.h"
#include "target/operations_list.h"
#include "target/server.h"
#include "target/system_helper.h"

/* System data, processes and services. A helper process does the work: see target/system_helper.h. This
 * file sends its output to the Controller. The packets are in common/system.h. */

enum { NUMBER_CHARS = 16, PROCESS_ID_BYTES = 4 };

struct query {
    struct alr_process *process; /* NULL: this entry is free. */
    bool output_ended;
    bool error_ended;
    bool complete;
    size_t size; /* Bytes in <data> that wait for the network. */
    size_t error_size;
    uint8_t data[ALR_BLOCK_BYTES];
    char error[ALR_MAX_RESULT_TEXT_BYTES];
};

/* The words for the helper after the process of the Target Tool. */
struct words {
    const char *word;
    char value[ALR_MAX_SERVICE_NAME_BYTES]; /* "": none. */
};

static struct query *queries; /* ALR_MAX_REQUESTS entries. */

bool alr_system_open(void)
{
    queries = alr_start_memory(ALR_MAX_REQUESTS, sizeof *queries);
    return queries != NULL;
}

static bool read_process_id(struct words *words, const uint8_t *data, size_t size)
{
    const uint32_t id = size == PROCESS_ID_BYTES ? alr_get_u32(data) : 0;
    words->word = "stop-process";
    /* A number always fits. */
    (void)snprintf(words->value, sizeof words->value, "%" PRIu32, id);
    return id > 0 && id <= ALR_MAX_PROCESS_ID;
}

static bool read_service(struct words *words, const uint8_t *data, size_t size)
{
    static const char *const actions[] = {
        [ALR_SERVICE_START] = "start", [ALR_SERVICE_STOP] = "stop", [ALR_SERVICE_RESTART] = "restart"};
    if (size < 2 || size - 1 >= sizeof words->value || data[0] == 0 ||
        data[0] >= sizeof actions / sizeof actions[0] || memchr(data + 1, '\0', size - 1) != NULL) {
        return false;
    }
    words->word = actions[data[0]];
    alr_copy(words->value, data + 1, size - 1);
    words->value[size - 1] = '\0';
    return true;
}

static bool read_words(uint16_t operation, struct words *words, const uint8_t *data, size_t size)
{
    switch (operation) {
    case ALR_OPERATION_SYSTEM_INFO:
        words->word = "info";
        return size == 0;
    case ALR_OPERATION_PROCESSES:
        words->word = "processes";
        return size == 0;
    case ALR_OPERATION_SERVICES:
        words->word = "services";
        return size == 0;
    case ALR_OPERATION_STOP_PROCESS:
        return read_process_id(words, data, size);
    case ALR_OPERATION_SERVICE:
        return read_service(words, data, size);
    default:
        return false;
    }
}

/* After an update, the Target Tool has two processes. Without one of them, it ends. */
static bool is_target_tool(uint32_t id)
{
    return id == alr_platform_process_id() || id == alr_server_service_process();
}

static struct alr_process *start_helper(const struct words *words)
{
    char service[NUMBER_CHARS];
    char program[ALR_MAX_PATH_BYTES];
    const char *const environment[] = {NULL};
    const char *const arguments[] = {
        program, ALR_HELPER_WORD, service, words->word, words->value[0] == '\0' ? NULL : words->value, NULL};
    const struct alr_process_options options = {
        .arguments = arguments,
        .environment = environment,
        /* The person possibly has no right to change services or to see each process. */
        .own_account = true};
    (void)snprintf(service, sizeof service, "%" PRIu32, alr_server_service_process()); /* It always fits. */
    return alr_platform_own_program(program, sizeof program) ? alr_process_start(&options) : NULL;
}

bool alr_system_start(struct alr_request *request, const uint8_t *arguments, size_t size)
{
    struct words words = {.word = NULL};
    if (!read_words(request->operation->id, &words, arguments, size)) {
        return false;
    }
    if (request->operation->id == ALR_OPERATION_STOP_PROCESS && is_target_tool(alr_get_u32(arguments))) {
        alr_request_finish(request, ALR_STATUS_FAILED, 0,
                           "This process is the Target Tool. Without it, alr has no access to the Target.");
        return false;
    }
    struct alr_process *process = start_helper(&words);
    if (process == NULL) {
        alr_request_finish(request, ALR_STATUS_TOO_MANY, 0, "Too many processes of alr run on the Target.");
        return false;
    }
    struct query *query = &queries[request->slot];
    assert(query->process == NULL);
    query->process = process;
    query->output_ended = false;
    query->error_ended = false;
    query->complete = false;
    query->size = 0;
    query->error_size = 0;
    return true;
}

static bool move_output(struct alr_stream *stream, struct query *query)
{
    if (query->size == 0 && !query->output_ended) {
        struct alr_io *io = alr_process_io(query->process, ALR_PROCESS_STDOUT);
        query->output_ended =
            io == NULL || alr_io_read(io, query->data, sizeof query->data, &query->size) == ALR_IO_CLOSED;
    }
    if (query->size == 0 || alr_stream_send(stream, ALR_SYSTEM_OUTPUT, query->data, query->size) == 0) {
        return false;
    }
    query->size = 0;
    return true;
}

/* Keeps the first bytes and reads the others too, so that the helper never waits. */
static bool read_error(struct query *query)
{
    uint8_t data[ALR_MAX_RESULT_TEXT_BYTES];
    size_t size = 0;
    struct alr_io *io = alr_process_io(query->process, ALR_PROCESS_STDERR);
    if (query->error_ended) {
        return false;
    }
    query->error_ended = io == NULL || alr_io_read(io, data, sizeof data, &size) == ALR_IO_CLOSED;
    const size_t space = sizeof query->error - 1 - query->error_size;
    const size_t kept = size < space ? size : space;
    alr_copy(query->error + query->error_size, data, kept);
    query->error_size += kept;
    return size > 0;
}

bool alr_system_step(struct alr_request *request)
{
    struct query *query = &queries[request->slot];
    uint32_t code = 0;
    const enum alr_process_state state = alr_process_state(query->process, &code);
    if (state == ALR_PROCESS_FAILED) {
        alr_request_finish(request, ALR_STATUS_FAILED, 0, alr_process_error(query->process));
        return true;
    }
    bool moved = move_output(request->stream, query);
    moved = read_error(query) || moved;
    if (state != ALR_PROCESS_ENDED || query->size > 0 || !query->output_ended || !query->error_ended) {
        return moved;
    }
    query->complete = true;
    query->error[query->error_size] = '\0';
    if (code == 0) {
        alr_request_finish(request, ALR_STATUS_OK, 0, "");
    } else {
        alr_request_finish(request, ALR_STATUS_FAILED, 0,
                           query->error_size == 0 ? "The Target cannot do this operation." : query->error);
    }
    return true;
}

void alr_system_stop(struct alr_request *request)
{
    struct query *query = &queries[request->slot];
    assert(query->process != NULL);
    if (!query->complete) {
        alr_process_kill(query->process);
    }
    alr_process_close(query->process);
    query->process = NULL;
}
