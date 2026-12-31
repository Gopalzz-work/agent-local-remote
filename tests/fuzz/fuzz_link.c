/* The packet reader and the decompression, on both sides of a connection. The first byte has the options. Then
 * parts follow: size (1, in units of 8 bytes) and bytes. After each part, a small program uses the streams. */

#include <stdio.h>
#include <stdlib.h>

#include "common/bytes.h"
#include "link/compress.h"
#include "link/link.h"

enum { OPENS = 1, COMPRESSION = 2, ONLY_LZ4 = 4, FULL_OUTPUT = 8, STREAMS = 40, UNIT = 8 };

int LLVMFuzzerTestOneInput(const uint8_t *data, size_t size);

static struct alr_link link;
static struct alr_stream pool[STREAMS];
static struct alr_stream *streams[STREAMS];

static void require(bool correct, const char *text)
{
    if (!correct) {
        (void)fprintf(stderr, "fuzz_link: %s\n", text);
        abort();
    }
}

static void decompress(const uint8_t *data, size_t size)
{
    static uint8_t space[ALR_BLOCK_BYTES];
    if (size < 2 || size - 2 > ALR_BLOCK_BYTES) {
        return;
    }
    const size_t full = alr_get_u16(data) % (ALR_BLOCK_BYTES + 1);
    /* Only the end of the memory has a guard of the sanitizer. */
    (void)alr_decompress(data + 2, size - 2, space + sizeof space - full, full);
}

/* The side that accepts: sends the data back, and ends at the end of the data or after a cancel. */
static void answer(size_t place)
{
    static const struct alr_result result = {.status = ALR_STATUS_OK, .text = "end"};
    struct alr_stream *stream = streams[place];
    struct alr_chunk chunk;
    while (alr_stream_peek(stream, &chunk)) {
        require(chunk.size <= ALR_BLOCK_BYTES, "A chunk is too large.");
        const size_t sent = alr_stream_send(stream, chunk.channel, chunk.data, chunk.size);
        if (sent == 0) {
            break;
        }
        alr_stream_consume(stream, sent);
    }
    if ((alr_stream_ended(stream) || alr_stream_canceled(stream)) && alr_stream_finish(stream, &result)) {
        streams[place] = NULL;
    }
}

/* The side that opens: reads the data and the result. */
static void read_all(size_t place)
{
    struct alr_stream *stream = streams[place];
    struct alr_chunk chunk;
    while (alr_stream_peek(stream, &chunk)) {
        alr_stream_consume(stream, chunk.size - chunk.size / 2);
    }
    if (alr_stream_result(stream) != NULL || place % 3 == 2) {
        alr_stream_release(stream);
        streams[place] = NULL;
    }
}

static void use_streams(uint32_t options)
{
    static const uint8_t content[] = {0, 1};
    for (size_t i = 0; i < STREAMS; i++) {
        if (streams[i] == NULL) {
            streams[i] = (options & OPENS) == 0 ? alr_stream_accept(&link)
                         : i < 4                ? alr_stream_open(&link, content, sizeof content)
                                                : NULL;
        }
        if (streams[i] != NULL && (options & OPENS) == 0) {
            answer(i);
        } else if (streams[i] != NULL) {
            read_all(i);
        }
    }
    size_t size = 0;
    (void)alr_link_output(&link, &size); /* Only the size is important. */
    require(size <= ALR_LINK_OUT_BYTES, "The output is too large.");
    alr_link_sent(&link, (options & FULL_OUTPUT) != 0 ? size / UNIT : size);
}

int LLVMFuzzerTestOneInput(const uint8_t *data, size_t size)
{
    if (size == 0) {
        return 0;
    }
    const uint32_t options = data[0];
    if ((options & ONLY_LZ4) != 0) {
        decompress(data + 1, size - 1);
        return 0;
    }
    alr_link_close(&link);
    alr_link_open(&link, (options & OPENS) != 0, pool, STREAMS);
    for (size_t i = 0; i < STREAMS; i++) {
        streams[i] = NULL;
    }
    if ((options & COMPRESSION) != 0) {
        alr_link_allow_compression(&link);
    }
    alr_link_hello(&link, true);
    size_t at = 1;
    while (at < size && link.error == NULL) {
        const size_t wanted = ((size_t)data[at] + 1) * UNIT;
        size_t space = 0;
        at++;
        uint8_t *in = alr_link_space(&link, &space);
        size_t part = wanted < size - at ? wanted : size - at;
        part = part < space ? part : space;
        alr_copy(in, data + at, part);
        alr_link_received(&link, part);
        at += part;
        use_streams(options);
    }
    return 0;
}
