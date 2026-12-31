/* A Target that knows the Controller, and answers each request with the content of a file.
 *   hostile_target <state folder> <file>
 * The file: channel (1), status (1), size of the text of the result (2), the text, the data. It prints its port. The test
 * stops the process. */

#include <stdbool.h>
#include <stdio.h>
#include <stdlib.h>

#include "access/identity.h"
#include "common/bytes.h"
#include "common/operations.h"
#include "common/program.h"
#include "link/secure.h"
#include "platform/files.h"
#include "platform/io.h"

enum { STREAMS = 4, ANSWER_BYTES = 65536, HEADER_BYTES = 4 };

struct answer {
    struct alr_stream *stream; /* NULL: there is no request. */
    size_t sent;
    size_t size;
    uint8_t channel;
    struct alr_result result;
    uint8_t data[ANSWER_BYTES];
};

static struct alr_secure secure;
static struct alr_stream streams[STREAMS];
static struct answer answer;

static bool read_answer(const char *path)
{
    size_t size = 0;
    if (alr_file_read(path, answer.data, sizeof answer.data, &size) != ALR_FILE_OK || size < HEADER_BYTES) {
        return false;
    }
    const size_t length = alr_get_u16(answer.data + 2);
    if (length > ALR_MAX_RESULT_TEXT_BYTES || length > size - HEADER_BYTES) {
        return false;
    }
    answer.channel = answer.data[0];
    answer.result = (struct alr_result){.status = answer.data[1]};
    alr_copy(answer.result.text, answer.data + HEADER_BYTES, length);
    answer.result.text[length] = '\0';
    answer.sent = HEADER_BYTES + length;
    answer.size = size;
    return true;
}

static bool start_answer(const char *path)
{
    struct alr_chunk chunk;
    answer.stream = alr_stream_accept(&secure.link);
    if (answer.stream == NULL || !alr_stream_peek(answer.stream, &chunk) || chunk.size < 2) {
        return false;
    }
    const uint16_t operation = alr_get_u16(chunk.data);
    alr_stream_consume(answer.stream, chunk.size);
    if (operation == ALR_OPERATION_INTRODUCE || !read_answer(path)) {
        answer.result = (struct alr_result){.status = ALR_STATUS_OK};
        answer.sent = 0;
        answer.size = 0;
    }
    return true;
}

static bool continue_answer(void)
{
    struct alr_chunk chunk;
    if (alr_stream_peek(answer.stream, &chunk)) {
        alr_stream_consume(answer.stream, chunk.size);
    }
    if (answer.sent < answer.size) {
        const size_t sent =
            alr_stream_send(answer.stream, answer.channel, answer.data + answer.sent, answer.size - answer.sent);
        answer.sent += sent;
        return sent > 0;
    }
    if (!alr_stream_finish(answer.stream, &answer.result)) {
        return false;
    }
    answer.stream = NULL;
    return true;
}

static void serve_one(struct alr_io *io, const struct alr_tls_context *tls, const char *path)
{
    if (!alr_secure_open(&secure, io, tls, streams, STREAMS, alr_platform_now_ms())) {
        return;
    }
    answer.stream = NULL;
    while (secure.phase != ALR_SECURE_CLOSED) {
        bool moved = alr_secure_step(&secure, alr_platform_now_ms());
        if (secure.phase == ALR_SECURE_CHECK_KEY) {
            alr_secure_admit(&secure);
        } else if (secure.phase == ALR_SECURE_READY) {
            moved = (answer.stream == NULL ? start_answer(path) : continue_answer()) || moved;
        }
        alr_io_wait(moved ? 0 : ALR_LOOP_MS);
    }
    alr_secure_close(&secure);
}

int main(int argc, char *argv[])
{
    struct alr_arguments arguments;
    struct alr_tls_identity identity;
    struct alr_tls_context tls;
    uint16_t port = 0;
    if (!alr_platform_start(argc, argv, &arguments) || arguments.count != 3 || !alr_io_start() ||
        !alr_identity_open(arguments.values[1], &identity) ||
        !alr_tls_context_open(&tls, ALR_TLS_TARGET, &identity)) {
        return EXIT_FAILURE;
    }
    struct alr_io *listener = alr_io_listen_tcp("127.0.0.1", 0, &port);
    if (listener == NULL || printf("%u\n", (unsigned int)port) < 0 || fflush(stdout) != 0) {
        return EXIT_FAILURE;
    }
    for (;;) {
        struct alr_io *io = alr_io_accept(listener);
        if (io != NULL) {
            serve_one(io, &tls, arguments.values[2]);
        } else {
            alr_io_wait(ALR_LOOP_MS);
        }
    }
}
