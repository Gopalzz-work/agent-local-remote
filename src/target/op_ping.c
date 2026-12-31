#include "target/operations_list.h"

/* Sends all data back. With no data, it shows only that the Target answers. */

bool alr_ping_start(struct alr_request *request, const uint8_t *arguments, size_t size)
{
    (void)request;
    (void)arguments;
    return size == 0;
}

bool alr_ping_step(struct alr_request *request)
{
    struct alr_chunk chunk;
    if (alr_stream_peek(request->stream, &chunk)) {
        const size_t sent = alr_stream_send(request->stream, chunk.channel, chunk.data, chunk.size);
        alr_stream_consume(request->stream, sent);
        return sent > 0;
    }
    if (alr_stream_ended(request->stream)) {
        alr_request_finish(request, ALR_STATUS_OK, 0, "");
        return true;
    }
    return false;
}
