/* Connects two links in memory and looks at the packets between them.
 *   compression_check <case>     exit code 0: the result is correct
 * It shows what goes to the other PC, which a test with TLS cannot see. */

#include <stdbool.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "common/bytes.h"
#include "link/link.h"

enum { POOL = 1, FULL_SIZE_FIELD = 12, MAX_PACKETS = 64 };

static struct alr_link controller;
static struct alr_link target;
static struct alr_stream controller_pool[POOL];
static struct alr_stream target_pool[POOL];
static uint8_t text[ALR_BLOCK_BYTES];
static uint8_t noise[ALR_BLOCK_BYTES];

/* Moves all packets. Returns the number of compressed packets. */
static size_t move(struct alr_link *from, struct alr_link *to)
{
    size_t compressed = 0;
    size_t size = 0;
    const uint8_t *bytes = alr_link_output(from, &size);
    while (size > 0) {
        const size_t packet = ALR_PACKET_HEADER_BYTES + (size_t)alr_get_u32(bytes + 8);
        size_t space = 0;
        uint8_t *in = alr_link_space(to, &space);
        if (packet > size || packet > space) {
            return SIZE_MAX;
        }
        compressed += bytes[2] != 0 ? 1U : 0U;
        alr_copy(in, bytes, packet);
        alr_link_received(to, packet);
        alr_link_sent(from, packet);
        bytes = alr_link_output(from, &size);
    }
    return compressed;
}

/* Makes the connection and one stream. NULL after an error. */
static struct alr_stream *connect_links(bool controller_allows, bool target_allows)
{
    static const uint8_t operation[2] = {0, 1};
    uint32_t random = 1;
    for (size_t i = 0; i < sizeof text; i++) {
        text[i] = (uint8_t)("a line of a source file\n"[i % 24]);
        random = (random * 1664525U) + 1013904223U;
        noise[i] = (uint8_t)(random >> 24U);
    }
    /* Frees the stream of an earlier connection. */
    alr_link_close(&controller);
    alr_link_close(&target);
    alr_link_open(&controller, true, controller_pool, POOL);
    alr_link_open(&target, false, target_pool, POOL);
    if (controller_allows) {
        alr_link_allow_compression(&controller);
    }
    if (target_allows) {
        alr_link_allow_compression(&target);
    }
    alr_link_hello(&controller, true);
    alr_link_hello(&target, true);
    if (move(&controller, &target) != 0 || move(&target, &controller) != 0) {
        return NULL;
    }
    struct alr_stream *stream = alr_stream_open(&controller, operation, sizeof operation);
    if (stream == NULL || move(&controller, &target) != 0) {
        return NULL;
    }
    struct alr_stream *accepted = alr_stream_accept(&target);
    if (accepted == NULL) {
        return NULL;
    }
    alr_stream_consume(accepted, sizeof operation);
    return stream;
}

/* True if the other side reads exactly this data. */
static bool arrives(const uint8_t *data, size_t size)
{
    size_t done = 0;
    struct alr_chunk chunk;
    while (done < size && alr_stream_peek(&target_pool[0], &chunk)) {
        if (chunk.size > size - done || memcmp(chunk.data, data + done, chunk.size) != 0) {
            return false;
        }
        done += chunk.size;
        alr_stream_consume(&target_pool[0], chunk.size);
    }
    return done == size && target.error == NULL && !alr_stream_peek(&target_pool[0], &chunk);
}

/* Sends one packet, reads it at the other side and returns the credit. <compressed> is what the packet must be. */
static bool sends(struct alr_stream *stream, const uint8_t *data, size_t size, bool compressed)
{
    return alr_stream_send(stream, 0, data, size) == size &&
           move(&controller, &target) == (compressed ? 1U : 0U) && arrives(data, size) &&
           move(&target, &controller) == 0;
}

static bool check_large_packet(void)
{
    struct alr_stream *stream = connect_links(true, true);
    size_t size = 0;
    if (stream == NULL || alr_stream_send(stream, 0, text, sizeof text) != sizeof text) {
        return false;
    }
    const uint8_t *bytes = alr_link_output(&controller, &size);
    return bytes[2] == ALR_PACKET_LZ4 && size < sizeof text / 10 && move(&controller, &target) == 1 &&
           arrives(text, sizeof text);
}

static bool check_small_packet(void)
{
    struct alr_stream *stream = connect_links(true, true);
    return stream != NULL && sends(stream, text, 511, false) && sends(stream, text, 512, true);
}

static bool check_noise(void)
{
    struct alr_stream *stream = connect_links(true, true);
    return stream != NULL && sends(stream, noise, sizeof noise, false);
}

/* After much data that does not compress, the sender tries only a few packets. So it needs some packets to
 * see that the data is different now, and then it compresses again. */
static bool check_stops_trying(void)
{
    struct alr_stream *stream = connect_links(true, true);
    size_t not_tried = 0;
    for (size_t i = 0; i < MAX_PACKETS; i++) {
        if (stream == NULL || !sends(stream, noise, sizeof noise, false)) {
            return false;
        }
    }
    for (; not_tried < MAX_PACKETS; not_tried++) {
        if (alr_stream_send(stream, 0, text, sizeof text) != sizeof text) {
            return false;
        }
        const size_t compressed = move(&controller, &target);
        if (!arrives(text, sizeof text) || move(&target, &controller) != 0) {
            return false;
        }
        if (compressed == 1) {
            break;
        }
    }
    return not_tried > 0 && not_tried <= 16 && sends(stream, text, sizeof text, true);
}

/* An older version and a Target with compression turned off send the same HELLO. */
static bool check_other_side_without(void)
{
    struct alr_stream *stream = connect_links(true, false);
    if (stream == NULL || !sends(stream, text, sizeof text, false)) {
        return false;
    }
    stream = connect_links(false, true);
    return stream != NULL && sends(stream, text, sizeof text, false);
}

/* Changes the size after decompression in the header of a correct packet. */
static bool refuses_size(uint32_t full_size, const char *error)
{
    struct alr_stream *stream = connect_links(true, true);
    size_t size = 0;
    size_t space = 0;
    if (stream == NULL || alr_stream_send(stream, 0, text, 8192) != 8192) {
        return false;
    }
    const uint8_t *bytes = alr_link_output(&controller, &size);
    uint8_t *in = alr_link_space(&target, &space);
    if (size > space) {
        return false;
    }
    alr_copy(in, bytes, size);
    alr_put_u32(in + FULL_SIZE_FIELD, full_size);
    alr_link_received(&target, size);
    return target.error != NULL && strcmp(target.error, error) == 0;
}

static bool check_wrong_size(void)
{
    static const char content[] = "A compressed packet has a wrong content.";
    return refuses_size(8191, content) && refuses_size(8193, content) &&
           refuses_size(ALR_BLOCK_BYTES + 1, "A packet has a wrong size.") &&
           refuses_size(UINT32_MAX, "A packet has a wrong size.");
}

/* Gives the Target one packet with 8 bytes that LZ4 cannot read. */
static void receive_damaged(void)
{
    const struct alr_packet packet = {
        .type = ALR_PACKET_DATA, .flags = ALR_PACKET_LZ4, .stream = 1, .size = 8, .full_size = ALR_BLOCK_BYTES};
    size_t space = 0;
    uint8_t *in = alr_link_space(&target, &space);
    alr_packet_write(&packet, in);
    for (size_t i = 0; i < 8; i++) {
        in[ALR_PACKET_HEADER_BYTES + i] = 0xFF;
    }
    alr_link_received(&target, ALR_PACKET_HEADER_BYTES + 8);
}

/* The credit counts the size after decompression. The last packet is damaged too, so the error shows that the
 * limit comes before the decompression. */
static bool check_limit_first(void)
{
    struct alr_stream *stream = connect_links(true, true);
    for (int i = 0; i < 7; i++) {
        if (stream == NULL || alr_stream_send(stream, 0, text, sizeof text) != sizeof text ||
            move(&controller, &target) != 1) {
            return false;
        }
    }
    receive_damaged();
    if (target.error == NULL || strcmp(target.error, "The other side sent more data than permitted.") != 0) {
        return false;
    }
    if (connect_links(true, true) == NULL) {
        return false;
    }
    receive_damaged();
    return target.error != NULL && strcmp(target.error, "A compressed packet has a wrong content.") == 0;
}

static bool check_not_permitted(void)
{
    if (connect_links(true, false) == NULL) {
        return false;
    }
    receive_damaged();
    return target.error != NULL &&
           strcmp(target.error, "The other side sent a compressed packet, but this side does not permit it.") == 0;
}

struct check {
    const char *name;
    bool (*run)(void);
};

static const struct check checks[] = {
    {"large_packet", check_large_packet},
    {"small_packet", check_small_packet},
    {"noise", check_noise},
    {"stops_trying", check_stops_trying},
    {"other_side_without", check_other_side_without},
    {"wrong_size", check_wrong_size},
    {"limit_first", check_limit_first},
    {"not_permitted", check_not_permitted},
};

int main(int argc, char *argv[])
{
    for (size_t i = 0; argc == 2 && i < sizeof checks / sizeof checks[0]; i++) {
        if (strcmp(argv[1], checks[i].name) == 0) {
            return checks[i].run() ? EXIT_SUCCESS : EXIT_FAILURE;
        }
    }
    (void)fprintf(stderr, "The case is unknown.\n"); /* The exit code reports the error too. */
    return EXIT_FAILURE;
}
