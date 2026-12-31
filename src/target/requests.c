#include "target/requests.h"

#include <assert.h>

#include "common/bytes.h"
#include "target/operations.h"

static struct alr_request requests[ALR_MAX_REQUESTS];
/* The request that gets the first turn. It changes, so that no request is always the last one. */
static size_t first;

static void start(struct alr_request *request, struct alr_stream *stream)
{
    struct alr_chunk content;
    request->stream = stream;
    request->operation = NULL;
    request->finished = false;
    if (!alr_stream_peek(stream, &content) || content.size < sizeof(uint16_t)) {
        alr_request_finish(request, ALR_STATUS_BAD_REQUEST, 0, "The request is empty.");
        return;
    }
    const struct alr_operation *operation = alr_operation_find(alr_get_u16(content.data));
    if (operation == NULL) {
        alr_request_finish(request, ALR_STATUS_UNKNOWN_OPERATION, 0,
                           "The Target Tool does not know this operation. It is possibly too old.");
    } else {
        /* One start function can serve more than one operation. */
        request->operation = operation;
        if (!operation->start(request, content.data + sizeof(uint16_t), content.size - sizeof(uint16_t))) {
            request->operation = NULL;
            if (!request->finished) {
                alr_request_finish(request, ALR_STATUS_BAD_REQUEST, 0,
                                   "The arguments of the request are wrong.");
            }
        }
    }
    alr_stream_consume(stream, content.size);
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
