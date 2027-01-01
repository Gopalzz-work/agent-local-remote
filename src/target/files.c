#include "target/files.h"

#include <assert.h>
#include <stdio.h>

#include "common/bytes.h"
#include "common/safe_text.h"
#include "link/local.h"
#include "platform/memory.h"
#include "platform/platform.h"
#include "platform/process.h"
#include "target/server.h"

/* The data that one request moves in one turn. */
enum { TURN_BLOCKS = 4, HEAD_BYTES = 4, LOG_BYTES = 512 };

/* A process that must end. */
struct ending {
    struct alr_process *process; /* NULL: this place is free. */
    uint64_t kill_time; /* 0: the Target Tool stopped it, and only waits for its end. */
};

/* A process for the files. */
struct helper {
    struct alr_process *process; /* NULL: none runs. */
    struct alr_local local;
    uint32_t number;     /* It changes when the process ends, and then all its requests end. */
    uint32_t users;      /* Requests that did not stop. */
    uint64_t idle_start; /* The last request stopped. */
    uint64_t cancel_end; /* Not 0: a canceled operation must end before this time. */
    size_t logged;
    char error[ALR_MAX_RESULT_TEXT_BYTES]; /* Why the last process ended. */
    struct ending endings[ALR_MAX_ENDING_FILES];
};

/* A request that another process does. */
struct relay {
    struct helper *helper;
    uint32_t number; /* Of the process that has it. */
    struct alr_stream *remote; /* NULL: the connection had no space for it. */
    bool end_sent;
    size_t size;
    uint8_t content[ALR_BLOCK_BYTES];
};

static struct helper helpers[2]; /* The person, then root. */
static struct relay *relays;     /* ALR_MAX_REQUESTS entries. */
static struct alr_stream *streams; /* ALR_MAX_REQUESTS entries, for both processes. */

bool alr_files_open(void)
{
    relays = alr_start_memory(ALR_MAX_REQUESTS, sizeof *relays);
    streams = alr_start_memory(ALR_MAX_REQUESTS, sizeof *streams);
    return relays != NULL && streams != NULL;
}

/* The processes. */

static struct ending *free_ending(struct helper *helper)
{
    for (size_t i = 0; i < ALR_MAX_ENDING_FILES; i++) {
        if (helper->endings[i].process == NULL) {
            return &helper->endings[i];
        }
    }
    return NULL;
}

/* Another program of the person can stop the process or change it, so that it does not end by itself. It would keep its
 * place in the list of the processes, and alr kill needs one too. */
static void check_endings(struct helper *helper, uint64_t now)
{
    for (size_t i = 0; i < ALR_MAX_ENDING_FILES; i++) {
        struct ending *ending = &helper->endings[i];
        uint32_t code = 0;
        if (ending->process == NULL) {
            continue;
        }
        const enum alr_process_state state = alr_process_state(ending->process, &code);
        if (state == ALR_PROCESS_ENDED || state == ALR_PROCESS_FAILED) {
            alr_process_close(ending->process);
            ending->process = NULL;
        } else if (ending->kill_time != 0 && now >= ending->kill_time) {
            /* It keeps its place until the system reports the end. One time is sufficient, and each call reads the list of
             * all processes of the system. */
            alr_process_kill(ending->process);
            ending->kill_time = 0;
        }
    }
}

/* Ends the connection. Without <kill>, the process sees the end of its input and ends. */
static void end(struct helper *helper, bool kill, const char *text)
{
    struct ending *ending = free_ending(helper);
    assert(helper->process != NULL && ending != NULL);
    /* A text that is too long is cut. */
    (void)snprintf(helper->error, sizeof helper->error, "%s", text);
    alr_link_close(&helper->local.link);
    helper->local.io = NULL; /* The streams belong to the process. */
    for (int i = 0; i < ALR_PROCESS_STREAMS; i++) {
        alr_process_close_io(helper->process, (enum alr_process_stream)i);
    }
    if (kill) {
        alr_process_kill(helper->process);
    }
    *ending = (struct ending){.process = helper->process, .kill_time = kill ? 0 : alr_platform_now_ms() + ALR_FILES_END_MS};
    helper->process = NULL;
    helper->number++;
}

static bool start_process(struct helper *helper, bool root)
{
    static const char *const arguments[] = {"files", NULL};
    static const char *const environment[] = {NULL};
    const struct alr_process_options options = {
        .arguments = arguments, .environment = environment, .root = root, .self = true};
    helper->process = alr_process_start(&options);
    if (helper->process == NULL) {
        return false;
    }
    helper->cancel_end = 0;
    helper->logged = 0;
    struct alr_io *in = alr_process_io(helper->process, ALR_PROCESS_STDOUT);
    struct alr_io *out = alr_process_io(helper->process, ALR_PROCESS_STDIN);
    if (in == NULL || out == NULL) {
        helper->local.io = NULL; /* The next turn finds the reason. */
        return true;
    }
    alr_local_open_two(&helper->local, in, out, true, streams, ALR_MAX_REQUESTS);
    alr_link_use_pool(&helper->local.link);
    return true;
}

/* A canceled operation still runs there. */
static bool has_canceled(const struct helper *helper)
{
    for (size_t i = 0; i < ALR_MAX_REQUESTS; i++) {
        if (streams[i].link == &helper->local.link && streams[i].abandoned) {
            return true;
        }
    }
    return false;
}

/* Only a defect writes there, for example a failed assertion. The text can come from another program of the person. */
static void copy_log(struct helper *helper)
{
    uint8_t text[LOG_BYTES];
    size_t size = 0;
    struct alr_io *io = alr_process_io(helper->process, ALR_PROCESS_STDERR);
    if (io == NULL) {
        return;
    }
    const enum alr_io_status status = alr_io_read(io, text, sizeof text, &size);
    if (status == ALR_IO_CLOSED) {
        alr_process_close_io(helper->process, ALR_PROCESS_STDERR);
    }
    if (size > 0 && helper->logged < ALR_MAX_FILES_LOG_BYTES) {
        helper->logged += size;
        size = alr_safe_bytes(text, size, ALR_SAFE_TABLE);
        (void)fwrite(text, 1, size, stderr); /* Only for the log. */
    }
}

static bool turn(struct helper *helper, uint64_t now)
{
    uint32_t code = 0;
    const bool open = helper->local.io != NULL;
    const bool moved = open && alr_local_step(&helper->local);
    const bool failed = !open || alr_local_failed(&helper->local);
    copy_log(helper);
    if (failed || !helper->local.link.hello_received) {
        /* Linux reports only here that the start was not possible. */
        const enum alr_process_state state = alr_process_state(helper->process, &code);
        if (failed || state == ALR_PROCESS_FAILED || state == ALR_PROCESS_ENDED) {
            const char *error = alr_process_error(helper->process);
            char text[ALR_MAX_RESULT_TEXT_BYTES];
            /* A text that is too long is cut. */
            (void)snprintf(text, sizeof text, "%s",
                           error[0] == '\0' ? "The process for the files of the Target ended before the result." : error);
            end(helper, true, text);
            return true;
        }
    }
    if (helper->cancel_end != 0) {
        if (!has_canceled(helper)) {
            helper->cancel_end = 0;
        } else if (now >= helper->cancel_end) {
            end(helper, true, "Another operation on files did not stop, possibly because of a network drive. So all of "
                              "them stopped. Try it again.");
            return true;
        }
    }
    if (helper->users == 0 && helper->cancel_end == 0 && now >= helper->idle_start + ALR_FILES_IDLE_MS) {
        end(helper, false, "");
    }
    return moved;
}

bool alr_files_turn(void)
{
    const uint64_t now = alr_platform_now_ms();
    bool moved = false;
    for (size_t i = 0; i < sizeof helpers / sizeof helpers[0]; i++) {
        if (helpers[i].process != NULL) {
            moved = turn(&helpers[i], now) || moved;
        }
        check_endings(&helpers[i], now);
    }
    return moved;
}

void alr_files_close(void)
{
    for (size_t i = 0; i < sizeof helpers / sizeof helpers[0]; i++) {
        if (helpers[i].process != NULL) {
            end(&helpers[i], false, "The Target Tool ends.");
        }
        for (size_t k = 0; k < ALR_MAX_ENDING_FILES; k++) {
            if (helpers[i].endings[k].process != NULL) {
                alr_process_close(helpers[i].endings[k].process);
                helpers[i].endings[k].process = NULL;
            }
        }
    }
}

/* The requests. */

bool alr_files_start(struct alr_request *request, const uint8_t *arguments, size_t size)
{
    struct relay *relay = &relays[request->slot];
    struct helper *helper = &helpers[request->root ? 1 : 0];
    if (size > sizeof relay->content - HEAD_BYTES) {
        return false;
    }
    /* A new process starts only if there is a place for its end. */
    if (helper->process == NULL && free_ending(helper) == NULL) {
        alr_request_finish(request, ALR_STATUS_TOO_MANY, 0,
                           "Old processes for the files of the Target do not end, possibly because of a network drive. "
                           "Try it again later, or use alr run.");
        return false;
    }
    if (helper->process == NULL && !start_process(helper, request->root)) {
        alr_request_finish(request, ALR_STATUS_TOO_MANY, 0, "Too many processes of alr run on the Target.");
        return false;
    }
    alr_put_u16(relay->content, alr_server_place(request->stream->link));
    alr_put_u16(relay->content + sizeof(uint16_t), request->operation->id);
    alr_copy(relay->content + HEAD_BYTES, arguments, size);
    relay->size = HEAD_BYTES + size;
    relay->helper = helper;
    relay->number = helper->number;
    relay->remote = NULL;
    relay->end_sent = false;
    helper->users++;
    return true;
}

static void finish(struct alr_request *request, const struct alr_result *result)
{
    switch (result->status) {
    case ALR_STATUS_OK:
    case ALR_STATUS_FAILED:
    case ALR_STATUS_BAD_REQUEST:
    case ALR_STATUS_TOO_MANY:
    case ALR_STATUS_CANCELED:
        alr_request_finish(request, (enum alr_status)result->status, result->code, result->text);
        break;
    default:
        alr_request_finish(request, ALR_STATUS_FAILED, 0, "The process for the files of the Target gave a wrong answer.");
        break;
    }
}

static bool move(struct alr_stream *from, struct alr_stream *to)
{
    struct alr_chunk chunk;
    bool moved = false;
    for (int i = 0; i < TURN_BLOCKS && alr_stream_peek(from, &chunk); i++) {
        const size_t sent = alr_stream_send(to, chunk.channel, chunk.data, chunk.size);
        if (sent == 0) {
            break;
        }
        alr_stream_consume(from, sent);
        moved = true;
    }
    return moved;
}

bool alr_files_step(struct alr_request *request)
{
    struct relay *relay = &relays[request->slot];
    const struct helper *helper = relay->helper;
    if (relay->number != helper->number) {
        alr_request_finish(request, ALR_STATUS_FAILED, 0, helper->error);
        return true;
    }
    if (helper->local.io == NULL) {
        return false; /* The next turn of the process finds the reason. */
    }
    if (relay->remote == NULL) {
        relay->remote = alr_stream_open(&relay->helper->local.link, relay->content, relay->size);
        return relay->remote != NULL;
    }
    const struct alr_result *result = alr_stream_result(relay->remote);
    if (result != NULL) {
        finish(request, result);
        return true;
    }
    bool moved = move(request->stream, relay->remote);
    if (!relay->end_sent && alr_stream_ended(request->stream) && alr_stream_end(relay->remote)) {
        relay->end_sent = true;
        moved = true;
    }
    return move(relay->remote, request->stream) || moved;
}

void alr_files_stop(struct alr_request *request)
{
    struct relay *relay = &relays[request->slot];
    struct helper *helper = relay->helper;
    const uint64_t now = alr_platform_now_ms();
    assert(helper->users > 0);
    helper->users--;
    helper->idle_start = now;
    /* With another number, the stream ended with its connection. Another request can already use its place. */
    if (relay->number == helper->number && relay->remote != NULL) {
        if (alr_stream_result(relay->remote) == NULL && helper->cancel_end == 0) {
            helper->cancel_end = now + ALR_FILES_CANCEL_MS;
        }
        alr_stream_release(relay->remote);
    }
    relay->remote = NULL;
}
