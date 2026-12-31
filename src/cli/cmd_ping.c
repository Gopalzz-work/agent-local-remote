#include <inttypes.h>
#include <stdio.h>
#include <string.h>

#include "cli/client.h"
#include "cli/commands.h"
#include "cli/output.h"
#include "common/program.h"

/* The address of a Target that answered always fits. */
enum { ANSWER_BYTES = ALR_MAX_ADDRESS_BYTES + 128 };

/* The state of the test data on its way to the Target and back. */
struct echo {
    uint32_t total;
    uint32_t sent;
    uint32_t received;
    bool ended;
    bool wrong;
};

/* The pattern does not repeat at the block size, so it finds a block at a wrong place. */
static uint8_t pattern(uint32_t position)
{
    return (uint8_t)((position ^ (position >> 8U) ^ (position >> 16U)) & 0xFFU);
}

static bool send_data(struct alr_stream *stream, struct echo *echo)
{
    uint8_t block[ALR_BLOCK_BYTES];
    const uint32_t left = echo->total - echo->sent;
    if (left == 0) {
        if (echo->ended) {
            return false;
        }
        echo->ended = alr_stream_end(stream);
        return echo->ended;
    }
    const uint32_t size = left < ALR_BLOCK_BYTES ? left : ALR_BLOCK_BYTES;
    for (uint32_t i = 0; i < size; i++) {
        block[i] = pattern(echo->sent + i);
    }
    const size_t sent = alr_stream_send(stream, 0, block, size);
    echo->sent += (uint32_t)sent;
    return sent > 0;
}

static bool receive_data(struct alr_stream *stream, struct echo *echo)
{
    struct alr_chunk chunk;
    if (!alr_stream_peek(stream, &chunk)) {
        return false;
    }
    for (size_t i = 0; i < chunk.size; i++) {
        echo->wrong = echo->wrong || echo->received >= echo->total ||
                      chunk.data[i] != pattern(echo->received);
        echo->received++;
    }
    alr_stream_consume(stream, chunk.size);
    return true;
}

static int print_answer(const char *target, const struct echo *echo, uint64_t time)
{
    if (echo->wrong || echo->received != echo->total) {
        return alr_program_error("The data came back with an error.");
    }
    char text[ANSWER_BYTES];
    if (echo->total == 0) {
        /* A text that is too long is cut. */
        (void)snprintf(text, sizeof text, "%s answered in %" PRIu64 " ms\n", target, time);
    } else {
        /* A text that is too long is cut. */
        (void)snprintf(text, sizeof text, "%s sent %" PRIu32 " bytes back in %" PRIu64 " ms\n", target,
                       echo->total, time);
    }
    alr_output_data_number("milliseconds", time);
    alr_output_data_number("bytes", echo->total);
    return alr_output_text(text);
}

static int ping(const char *target, uint32_t bytes)
{
    struct echo echo = {.total = bytes};
    const uint64_t start = alr_platform_now_ms();
    struct alr_stream *stream = alr_client_request(ALR_OPERATION_PING, target, NULL, 0);
    if (stream == NULL) {
        return ALR_EXIT_ERROR;
    }
    const struct alr_result *result = alr_stream_result(stream);
    while (result == NULL) {
        const bool sent = send_data(stream, &echo);
        const bool received = receive_data(stream, &echo);
        if (!alr_client_turn(sent || received)) {
            return alr_client_report_lost();
        }
        result = alr_stream_result(stream);
    }
    if (result->status != ALR_STATUS_OK) {
        return alr_client_report(result);
    }
    return print_answer(target, &echo, alr_platform_now_ms() - start);
}

int alr_command_ping(const struct alr_arguments *arguments)
{
    uint32_t bytes = 0;
    const bool with_bytes = arguments->count == 3 && strcmp(arguments->values[1], "--bytes") == 0 &&
                            alr_parse_number(arguments->values[2], 1, UINT32_MAX - 1, &bytes);
    if ((arguments->count != 1 && !with_bytes) || arguments->values[0][0] == '\0') {
        return ALR_EXIT_USAGE;
    }
    const int code = alr_client_open() ? ping(arguments->values[0], bytes) : ALR_EXIT_ERROR;
    alr_client_close();
    return code;
}
