#include "target/requests.h"

#include <assert.h>
#include <stdio.h>

#include "common/bytes.h"
#include "common/release.h"
#include "target/operations.h"

static struct alr_request requests[ALR_MAX_REQUESTS];
/* The request that gets the first turn. It changes, so that no request is always the last one. */
static size_t first;
static bool refuses;
static bool holds;
static bool from_tool;
static const char *tool_problem; /* See alr_requests_from_tool. */

static const char not_started[] =
    "The Target Tool starts a new version now. The operation did not start. Try it again.";

/* False if the Target Tool does not start new requests of this Controller. The result is then ready. */
static bool permitted(struct alr_request *request)
{
    char text[ALR_MAX_RESULT_TEXT_BYTES];
    const char *version = request->stream->link->version;
    if (refuses) {
        alr_request_finish(request, ALR_STATUS_RESTARTS, 0, not_started);
        return false;
    }
    if (tool_problem != NULL) {
        alr_request_finish(request, ALR_STATUS_FAILED, 0, tool_problem);
        return false;
    }
    if (alr_release_newer(alr_release_oldest_controller(), version)) {
        /* It always fits. */
        (void)snprintf(text, sizeof text,
                       "This Controller has alr version %s, which is too old. The Target Tool has version %s and needs "
                       "version %s or later on the Controller. Install a newer alr on this PC.",
                       version, alr_release(), alr_release_oldest_controller());
        alr_request_finish(request, ALR_STATUS_CONTROLLER_TOO_OLD, 0, text);
        return false;
    }
    return true;
}

/* The content of an OPEN packet. */
struct call {
    const struct alr_operation *operation; /* NULL: this version does not know it. */
    uint16_t controller;
    bool root;
    const uint8_t *arguments;
    size_t size;
};

static bool take_number(struct call *call, uint16_t *number)
{
    if (call->size < sizeof *number) {
        return false;
    }
    *number = alr_get_u16(call->arguments);
    call->arguments += sizeof *number;
    call->size -= sizeof *number;
    return true;
}

/* Returns false if the content is not complete. */
static bool read_call(const struct alr_chunk *content, struct call *call)
{
    uint16_t id = 0;
    *call = (struct call){.arguments = content->data, .size = content->size};
    if (from_tool) {
        const bool complete = take_number(call, &call->controller) && take_number(call, &id);
        call->operation = complete ? alr_file_operation_find(id) : NULL;
        return complete;
    }
    if (!take_number(call, &id)) {
        return false;
    }
    call->root = id == ALR_OPERATION_AS_ROOT;
    if (call->root && !take_number(call, &id)) {
        return false;
    }
    /* A command has its own option for root. */
    call->operation = call->root && alr_file_operation_find(id) == NULL ? NULL : alr_operation_find(id);
    return true;
}

static void start(struct alr_request *request, struct alr_stream *stream)
{
    struct alr_chunk content;
    struct call call;
    request->stream = stream;
    request->operation = NULL;
    request->changes = false;
    request->finished = false;
    request->held = false;
    if (!alr_stream_peek(stream, &content) || !read_call(&content, &call)) {
        alr_request_finish(request, ALR_STATUS_BAD_REQUEST, 0, "The request is empty.");
        return;
    }
    if (!permitted(request)) {
        alr_stream_consume(stream, content.size);
        return;
    }
    const struct alr_operation *operation = call.operation;
    if (operation != NULL && operation->changes && holds) {
        request->held = true; /* The content stays in the stream. */
        return;
    }
    if (operation == NULL) {
        alr_request_finish(request, ALR_STATUS_UNKNOWN_OPERATION, 0,
                           "The Target Tool does not know this operation. It is possibly too old.");
    } else {
        /* One start function can serve more than one operation. */
        request->operation = operation;
        request->changes = operation->changes;
        request->root = call.root;
        request->controller = call.controller;
        if (!operation->start(request, call.arguments, call.size)) {
            request->operation = NULL;
            if (!request->finished) {
                alr_request_finish(request, ALR_STATUS_BAD_REQUEST, 0,
                                   "The arguments of the request are wrong.");
            }
        }
    }
    alr_stream_consume(stream, content.size);
}

void alr_requests_from_tool(const char *problem)
{
    from_tool = true;
    tool_problem = problem;
}

bool alr_requests_accept(struct alr_link *link)
{
    bool started = false;
    for (size_t i = 0; i < ALR_MAX_REQUESTS; i++) {
        if (requests[i].stream != NULL) {
            continue;
        }
        struct alr_stream *stream = alr_stream_accept(link);
        if (stream == NULL) {
            break;
        }
        requests[i].slot = i;
        start(&requests[i], stream);
        started = true;
    }
    return started;
}

static void stop(struct alr_request *request)
{
    if (request->operation != NULL && request->operation->stop != NULL) {
        request->operation->stop(request);
    }
    request->operation = NULL;
}

static bool step(struct alr_request *request)
{
    if (!request->finished && alr_stream_canceled(request->stream)) {
        alr_request_finish(request, ALR_STATUS_CANCELED, 0, "The request was canceled.");
    }
    if (!request->finished && request->held) {
        if (holds) {
            return false;
        }
        start(request, request->stream);
        return true;
    }
    if (!request->finished) {
        assert(request->operation != NULL);
        return request->operation->step(request);
    }
    stop(request);
    if (!alr_stream_finish(request->stream, &request->result)) {
        return false;
    }
    request->stream = NULL;
    return true;
}

bool alr_requests_step(void)
{
    bool moved = false;
    first = (first + 1) % ALR_MAX_REQUESTS;
    for (size_t i = 0; i < ALR_MAX_REQUESTS; i++) {
        struct alr_request *request = &requests[(first + i) % ALR_MAX_REQUESTS];
        if (request->stream != NULL) {
            moved = step(request) || moved;
        }
    }
    return moved;
}

void alr_requests_drop_others(const struct alr_link *link, const struct alr_stream *keep)
{
    for (size_t i = 0; i < ALR_MAX_REQUESTS; i++) {
        if (requests[i].stream != NULL && requests[i].stream->link == link && requests[i].stream != keep) {
            stop(&requests[i]);
            requests[i].stream = NULL;
        }
    }
}

bool alr_requests_busy(void)
{
    for (size_t i = 0; i < ALR_MAX_REQUESTS; i++) {
        if (requests[i].stream != NULL && requests[i].changes) {
            return true;
        }
    }
    return false;
}

void alr_requests_hold(bool hold)
{
    holds = hold;
}

void alr_requests_refuse(void)
{
    assert(!alr_requests_busy());
    refuses = true;
    for (size_t i = 0; i < ALR_MAX_REQUESTS; i++) {
        if (requests[i].stream != NULL && !requests[i].finished) {
            alr_request_finish(&requests[i], ALR_STATUS_RESTARTS, 0,
                               requests[i].held ? not_started
                                                : "The Target Tool starts a new version now. The operation stopped before "
                                                  "its end and changed nothing. Try it again.");
        }
    }
}

void alr_requests_drop(const struct alr_link *link)
{
    alr_requests_drop_others(link, NULL);
}

bool alr_requests_run(const struct alr_link *link)
{
    for (size_t i = 0; i < ALR_MAX_REQUESTS; i++) {
        if (requests[i].stream != NULL && requests[i].stream->link == link) {
            return true;
        }
    }
    return false;
}
