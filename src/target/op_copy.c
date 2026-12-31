#include <assert.h>
#include <stdio.h>
#include <string.h>

#include "common/copy.h"
#include "copy/copy.h"
#include "platform/memory.h"
#include "target/operations_list.h"

/* Copies a file or a folder. See common/copy.h. The code of a good result of PUT is the number of files. */

struct copy {
    const struct alr_request *request; /* NULL: this place is free. */
    const struct alr_link *link;       /* The Controller. */
    bool puts;
    struct alr_sender sender;
    struct alr_receiver receiver;
};

static struct copy *copies; /* ALR_MAX_COPIES entries. */

bool alr_copy_open(void)
{
    copies = alr_start_memory(ALR_MAX_COPIES, sizeof *copies);
    return copies != NULL;
}

static struct copy *find(const struct alr_request *request)
{
    for (size_t i = 0; i < ALR_MAX_COPIES; i++) {
        if (copies[i].request == request) {
            return &copies[i];
        }
    }
    return NULL;
}

static struct copy *take_place(struct alr_request *request, bool puts)
{
    struct copy *copy = find(NULL);
    const struct alr_link *link = request->stream->link;
    size_t count = 0;
    for (size_t i = 0; i < ALR_MAX_COPIES; i++) {
        count += copies[i].request != NULL && copies[i].link == link ? 1U : 0U;
    }
    if (count >= ALR_MAX_COPIES_PER_CONTROLLER) {
        _Static_assert(ALR_MAX_COPIES_PER_CONTROLLER == 4U, "Change the text below too.");
        alr_request_finish(request, ALR_STATUS_TOO_MANY, 0,
                           "4 copies of this Controller run on the Target. Wait until one ends.");
        return NULL;
    }
    if (copy == NULL) {
        alr_request_finish(request, ALR_STATUS_TOO_MANY, 0, "Too many copies run at the same time.");
        return NULL;
    }
    copy->request = request;
    copy->link = link;
    copy->puts = puts;
    return copy;
}

bool alr_put_start(struct alr_request *request, const uint8_t *arguments, size_t size)
{
    char path[ALR_MAX_FILE_PATH_BYTES];
    struct copy *copy = alr_request_path(request, arguments, size, path) ? take_place(request, true) : NULL;
    if (copy == NULL) {
        return false;
    }
    alr_receiver_start(&copy->receiver, path);
    return true;
}

bool alr_get_start(struct alr_request *request, const uint8_t *arguments, size_t size)
{
    char path[ALR_MAX_FILE_PATH_BYTES];
    struct copy *copy = alr_request_path(request, arguments, size, path) ? take_place(request, false) : NULL;
    if (copy == NULL) {
        return false;
    }
    if (!alr_sender_start(&copy->sender, path, NULL)) {
        alr_request_finish(request, ALR_STATUS_FAILED, 0, copy->sender.report.error);
        alr_copy_stop(request);
        return false;
    }
    return true;
}

bool alr_put_step(struct alr_request *request)
{
    struct copy *copy = find(request);
    bool moved = false;
    assert(copy != NULL && copy->puts);
    struct alr_receiver *receiver = &copy->receiver;
    const enum alr_copy_state state = alr_receiver_step(receiver, request->stream, &moved);
    if (state == ALR_COPY_FAILED) {
        alr_request_finish(request, ALR_STATUS_FAILED, 0, receiver->report.error);
        return true;
    }
    if (receiver->commit_end == 0 && alr_stream_ended(request->stream)) {
        if (state == ALR_COPY_DONE) {
            alr_request_finish(request, ALR_STATUS_OK, (uint32_t)(receiver->report.files & UINT32_MAX), "");
        } else {
            alr_request_finish(request, ALR_STATUS_BAD_REQUEST, 0, "The copy is not complete.");
        }
        return true;
    }
    return moved;
}

bool alr_get_step(struct alr_request *request)
{
    struct copy *copy = find(request);
    bool moved = false;
    assert(copy != NULL && !copy->puts);
    const enum alr_copy_state state = alr_sender_step(&copy->sender, request->stream, &moved);
    if (state != ALR_COPY_MORE) {
        alr_request_finish(request, state == ALR_COPY_DONE ? ALR_STATUS_OK : ALR_STATUS_FAILED, 0,
                           copy->sender.report.error);
        return true;
    }
    return moved;
}

void alr_copy_stop(struct alr_request *request)
{
    struct copy *copy = find(request);
    assert(copy != NULL);
    if (copy->puts) {
        alr_receiver_stop(&copy->receiver);
    } else {
        alr_sender_stop(&copy->sender);
    }
    copy->request = NULL;
}
