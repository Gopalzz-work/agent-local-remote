#include "link/link.h"

#include <assert.h>
#include <string.h>

#include "common/bytes.h"
#include "common/release.h"
#include "common/safe_text.h"

/* Received data is in a ring. Each part starts with its channel and its size. */
enum { PART_HEADER_BYTES = 4, HELLO_FIXED_BYTES = 4, RESULT_FIXED_BYTES = 8 };

/* The fixed bytes of HELLO: access (1), features (1), zero (2). An older version sends a zero for the
 * features and does not read them. */
enum { HELLO_ACCESS = 0, HELLO_FEATURES = 1 };
#define FEATURE_LZ4 0x01U /* The side that sends HELLO can read compressed packets. */

/* A packet costs its content and its header. So the ring always has space for the part headers, and a
 * flood of small packets cannot fill it. */
#define COST(size) ((uint32_t)(size) + ALR_PACKET_HEADER_BYTES)
/* The other side gets its credit back in pieces of this size. */
#define RETURN_BYTES (ALR_STREAM_WINDOW_BYTES / 4U)

_Static_assert((unsigned int)PART_HEADER_BYTES <= ALR_PACKET_HEADER_BYTES, "The ring can overflow.");
/* The small packets of one stream that can wait at the same time: END, CANCEL, and WINDOW for each piece of the credit. */
#define SMALL_BYTES \
    (2U * ALR_PACKET_HEADER_BYTES + \
     (ALR_STREAM_WINDOW_BYTES / RETURN_BYTES) * (ALR_PACKET_HEADER_BYTES + (unsigned int)sizeof(uint32_t)))
/* Without this space, both sides can wait for each other: a side with a full output does not read. */
_Static_assert(ALR_MAX_REQUESTS >= ALR_MAX_STREAMS_PER_LINK, "alr_link_use_pool has the largest number of streams.");
_Static_assert(ALR_LINK_SPARE_BYTES >= ALR_MAX_REQUESTS * SMALL_BYTES + ALR_PACKET_HEADER_BYTES + RESULT_FIXED_BYTES +
                                           ALR_MAX_RESULT_TEXT_BYTES,
               "The small packets of all streams and a result must fit after a data packet.");

void alr_link_open(struct alr_link *link, bool opens, struct alr_stream *pool, size_t pool_size)
{
    assert(link != NULL && pool != NULL && pool_size > 0);
    link->pool = pool;
    link->pool_size = pool_size;
    link->stream_limit = ALR_MAX_STREAMS_PER_LINK;
    link->opens = opens;
    link->hello_received = false;
    link->version[0] = '\0';
    link->admitted = false;
    link->compression = false;
    link->compresses = false;
    link->pong_due = false;
    link->pong_received = false;
    link->last_id = 0;
    link->error = NULL;
    link->in_used = 0;
    link->out_start = 0;
    link->out_end = 0;
}

void alr_link_use_pool(struct alr_link *link)
{
    assert(link != NULL && link->pool_size <= ALR_MAX_REQUESTS);
    link->stream_limit = link->pool_size;
}

void alr_link_close(struct alr_link *link)
{
    assert(link != NULL);
    for (size_t i = 0; i < link->pool_size; i++) {
        if (link->pool[i].link == link) {
            link->pool[i].link = NULL;
        }
    }
}

/* Output */

static size_t out_free(const struct alr_link *link)
{
    return ALR_LINK_OUT_BYTES - (link->out_end - link->out_start);
}

/* Returns space for the content of the packet, or NULL if the packet and <spare> bytes do not fit. */
static uint8_t *put_packet(struct alr_link *link, const struct alr_packet *packet, size_t spare)
{
    const size_t total = ALR_PACKET_HEADER_BYTES + (size_t)packet->size;
    if (link->error != NULL || out_free(link) < total + spare) {
        return NULL;
    }
    if (ALR_LINK_OUT_BYTES - link->out_end < total) {
        alr_move(link->out, link->out + link->out_start, link->out_end - link->out_start);
        link->out_end -= link->out_start;
        link->out_start = 0;
    }
    uint8_t *space = link->out + link->out_end;
    alr_packet_write(packet, space);
    link->out_end += total;
    return space + ALR_PACKET_HEADER_BYTES;
}

static struct alr_packet packet_of(enum alr_packet_type type, uint32_t stream, size_t size)
{
    return (struct alr_packet){
        .type = (uint8_t)type, .stream = stream, .size = (uint32_t)size, .full_size = (uint32_t)size};
}

static bool put_empty(struct alr_link *link, enum alr_packet_type type, uint32_t stream)
{
    const struct alr_packet packet = packet_of(type, stream, 0);
    return put_packet(link, &packet, 0) != NULL;
}

static bool put_result(struct alr_link *link, uint32_t stream, const struct alr_result *result)
{
    const char *end = memchr(result->text, '\0', sizeof result->text);
    const size_t length = end == NULL ? ALR_MAX_RESULT_TEXT_BYTES : (size_t)(end - result->text);
    const struct alr_packet packet = packet_of(ALR_PACKET_RESULT, stream, RESULT_FIXED_BYTES + length);
    uint8_t *content = put_packet(link, &packet, 0);
    if (content == NULL) {
        return false;
    }
    alr_put_u32(content, result->status);
    alr_put_u32(content + 4, result->code);
    alr_copy(content + RESULT_FIXED_BYTES, result->text, length);
    return true;
}

void alr_link_allow_compression(struct alr_link *link)
{
    assert(link != NULL && link->out_end == 0 && !link->hello_received);
    link->compression = true;
}

void alr_link_hello(struct alr_link *link, bool admit)
{
    assert(link != NULL && link->out_end == 0);
    const char *version = alr_release();
    const size_t length = strlen(version);
    const struct alr_packet packet = packet_of(ALR_PACKET_HELLO, 0, HELLO_FIXED_BYTES + length);
    uint8_t *content = put_packet(link, &packet, 0);
    if (content == NULL) {
        return; /* Not possible, because the output is empty. */
    }
    alr_put_u32(content, 0);
    content[HELLO_ACCESS] = admit ? 1 : 0;
    content[HELLO_FEATURES] = link->compression ? FEATURE_LZ4 : 0;
    alr_copy(content + HELLO_FIXED_BYTES, version, length);
}

void alr_link_ping(struct alr_link *link)
{
    assert(link != NULL);
    link->pong_received = false;
    /* With a full output, the other side does not read. Then the missing answer is correct. */
    (void)put_empty(link, ALR_PACKET_PING, 0);
}

/* Sends the small packets that wait. Each one is only a mark until there is space for it. */
static void put_waiting(struct alr_link *link)
{
    if (link->pong_due && put_empty(link, ALR_PACKET_PONG, 0)) {
        link->pong_due = false;
    }
    for (size_t i = 0; i < link->pool_size; i++) {
        struct alr_stream *stream = &link->pool[i];
        if (stream->link != link) {
            continue;
        }
        if (stream->cancel_due && put_empty(link, ALR_PACKET_CANCEL, stream->id)) {
            stream->cancel_due = false;
        }
        if (stream->returned >= RETURN_BYTES && !stream->end_received && !stream->has_result) {
            const struct alr_packet packet = packet_of(ALR_PACKET_WINDOW, stream->id, sizeof(uint32_t));
            uint8_t *content = put_packet(link, &packet, 0);
            if (content != NULL) {
                alr_put_u32(content, stream->returned);
                stream->receive_credit += stream->returned;
                stream->returned = 0;
            }
        }
    }
}

const uint8_t *alr_link_output(struct alr_link *link, size_t *size)
{
    assert(link != NULL && size != NULL);
    put_waiting(link);
    *size = link->out_end - link->out_start;
    return link->out + link->out_start;
}

void alr_link_sent(struct alr_link *link, size_t size)
{
    assert(size <= link->out_end - link->out_start);
    link->out_start += size;
    if (link->out_start == link->out_end) {
        link->out_start = 0;
        link->out_end = 0;
    }
}

/* Received data of a stream */

static void ring_put(struct alr_stream *stream, const uint8_t *data, size_t size)
{
    assert(size <= ALR_STREAM_WINDOW_BYTES - stream->used);
    const size_t end = (stream->start + stream->used) % ALR_STREAM_WINDOW_BYTES;
    const size_t tail = ALR_STREAM_WINDOW_BYTES - end;
    const size_t first = size < tail ? size : tail;
    alr_copy(stream->data + end, data, first);
    alr_copy(stream->data, data + first, size - first);
    stream->used += size;
}

static void ring_skip(struct alr_stream *stream, size_t size)
{
    assert(size <= stream->used);
    stream->start = (stream->start + size) % ALR_STREAM_WINDOW_BYTES;
    stream->used -= size;
}

static uint32_t ring_byte(const struct alr_stream *stream, size_t offset)
{
    return stream->data[(stream->start + offset) % ALR_STREAM_WINDOW_BYTES];
}

/* Reads the header of the next part. After this, the ring starts with the data of the part. */
static void next_part(struct alr_stream *stream)
{
    if (stream->part_left > 0 || stream->used == 0) {
        return;
    }
    stream->part_channel = (uint8_t)ring_byte(stream, 0);
    stream->part_left =
        (ring_byte(stream, 1) << 16U) | (ring_byte(stream, 2) << 8U) | ring_byte(stream, 3);
    ring_skip(stream, PART_HEADER_BYTES);
}

/* Returns an error text if the other side sent more than its credit. The limits apply to the size after
 * decompression, and they come before it. */
static const char *store(struct alr_stream *stream, const struct alr_packet *packet, const uint8_t *content)
{
    static uint8_t unpacked[ALR_BLOCK_BYTES];
    const uint32_t size = packet->full_size;
    const uint8_t *data = content;
    if (COST(size) > stream->receive_credit) {
        return "The other side sent more data than permitted.";
    }
    stream->receive_credit -= COST(size);
    if (stream->abandoned) {
        return NULL;
    }
    if ((packet->flags & ALR_PACKET_LZ4) != 0) {
        if (!alr_decompress(content, packet->size, unpacked, size)) {
            return "A compressed packet has a wrong content.";
        }
        data = unpacked;
    }
    uint8_t header[PART_HEADER_BYTES];
    alr_put_u32(header, size); /* The size needs less than 24 bits, so the first byte is free. */
    header[0] = packet->channel;
    ring_put(stream, header, sizeof header);
    ring_put(stream, data, size);
    next_part(stream);
    return NULL;
}

bool alr_stream_peek(const struct alr_stream *stream, struct alr_chunk *chunk)
{
    assert(stream != NULL && stream->link != NULL && chunk != NULL);
    const size_t tail = ALR_STREAM_WINDOW_BYTES - stream->start;
    chunk->channel = stream->part_channel;
    chunk->data = stream->data + stream->start;
    chunk->size = stream->part_left < tail ? stream->part_left : tail;
    return chunk->size > 0;
}

void alr_stream_consume(struct alr_stream *stream, size_t size)
{
    assert(stream != NULL && stream->link != NULL && size <= stream->part_left);
    ring_skip(stream, size);
    stream->part_left -= (uint32_t)size;
    stream->returned += (uint32_t)size;
    if (stream->part_left == 0) {
        stream->returned += ALR_PACKET_HEADER_BYTES;
        next_part(stream);
    }
}

/* Streams */

static struct alr_stream *find(const struct alr_link *link, uint32_t id)
{
    for (size_t i = 0; i < link->pool_size; i++) {
        if (link->pool[i].link == link && link->pool[i].id == id) {
            return &link->pool[i];
        }
    }
    return NULL;
}

/* Returns NULL if the link has too many streams or the pool is full. */
static struct alr_stream *stream_new(struct alr_link *link, uint32_t id)
{
    struct alr_stream *stream = NULL;
    size_t count = 0;
    for (size_t i = 0; i < link->pool_size; i++) {
        count += link->pool[i].link == link ? 1U : 0U;
        if (link->pool[i].link == NULL) {
            stream = &link->pool[i];
        }
    }
    if (stream == NULL || count >= link->stream_limit) {
        return NULL;
    }
    stream->link = link;
    stream->id = id;
    stream->taken = false;
    stream->abandoned = false;
    stream->end_received = false;
    stream->cancel_due = false;
    stream->canceled = false;
    stream->has_result = false;
    stream->send_credit = ALR_STREAM_WINDOW_BYTES;
    stream->receive_credit = ALR_STREAM_WINDOW_BYTES;
    stream->returned = 0;
    stream->part_left = 0;
    stream->part_channel = 0;
    stream->compressor = (struct alr_compressor){0};
    stream->start = 0;
    stream->used = 0;
    return stream;
}

struct alr_stream *alr_stream_open(struct alr_link *link, const uint8_t *content, size_t size)
{
    assert(link != NULL && link->opens && content != NULL);
    assert(size >= sizeof(uint16_t) && size <= ALR_BLOCK_BYTES);
    if (link->last_id == UINT32_MAX) {
        link->error = "The connection had too many requests.";
        return NULL;
    }
    const struct alr_packet packet = packet_of(ALR_PACKET_OPEN, link->last_id + 1, size);
    if (out_free(link) < ALR_PACKET_HEADER_BYTES + size + ALR_LINK_SPARE_BYTES) {
        return NULL;
    }
    struct alr_stream *stream = stream_new(link, packet.stream);
    if (stream == NULL) {
        return NULL;
    }
    uint8_t *space = put_packet(link, &packet, ALR_LINK_SPARE_BYTES);
    if (space == NULL) {
        stream->link = NULL;
        return NULL;
    }
    alr_copy(space, content, size);
    link->last_id = packet.stream;
    stream->taken = true;
    stream->send_credit -= COST(size);
    return stream;
}

void alr_stream_cancel(struct alr_stream *stream)
{
    assert(stream != NULL && stream->link != NULL && stream->link->opens);
    if (!stream->canceled && !stream->has_result) {
        stream->canceled = true;
        stream->cancel_due = true;
    }
}

void alr_stream_release(struct alr_stream *stream)
{
    if (stream->has_result) {
        stream->link = NULL;
        return;
    }
    alr_stream_cancel(stream);
    stream->abandoned = true;
}

const struct alr_result *alr_stream_result(const struct alr_stream *stream)
{
    assert(stream != NULL && stream->link != NULL);
    return stream->has_result && stream->part_left == 0 ? &stream->result : NULL;
}

struct alr_stream *alr_stream_accept(struct alr_link *link)
{
    assert(link != NULL && !link->opens);
    for (size_t i = 0; i < link->pool_size; i++) {
        struct alr_stream *stream = &link->pool[i];
        if (stream->link == link && !stream->taken) {
            stream->taken = true;
            return stream;
        }
    }
    return NULL;
}

bool alr_stream_canceled(const struct alr_stream *stream)
{
    assert(stream != NULL && stream->link != NULL);
    return stream->canceled;
}

bool alr_stream_finish(struct alr_stream *stream, const struct alr_result *result)
{
    assert(stream != NULL && stream->link != NULL && !stream->link->opens && result != NULL);
    if (!put_result(stream->link, stream->id, result)) {
        return false;
    }
    stream->link = NULL;
    return true;
}

size_t alr_stream_send(struct alr_stream *stream, uint8_t channel, const uint8_t *data, size_t size)
{
    assert(stream != NULL && stream->link != NULL && data != NULL);
    const size_t part = size < ALR_BLOCK_BYTES ? size : ALR_BLOCK_BYTES;
    struct alr_packet packet = packet_of(ALR_PACKET_DATA, stream->id, part);
    packet.channel = channel;
    if (part == 0 || COST(part) > stream->send_credit) {
        return 0;
    }
    uint8_t *space = put_packet(stream->link, &packet, ALR_LINK_SPARE_BYTES);
    if (space == NULL) {
        return 0;
    }
    const size_t packed =
        stream->link->compresses ? alr_compress(&stream->compressor, data, part, space) : 0;
    if (packed > 0) {
        packet.flags = ALR_PACKET_LZ4;
        packet.size = (uint32_t)packed;
        alr_packet_write(&packet, space - ALR_PACKET_HEADER_BYTES);
        stream->link->out_end -= part - packed;
    } else {
        alr_copy(space, data, part);
    }
    stream->send_credit -= COST(part); /* Without compression, so that the ring of the receiver has space. */
    return part;
}

bool alr_stream_end(struct alr_stream *stream)
{
    assert(stream != NULL && stream->link != NULL);
    return put_empty(stream->link, ALR_PACKET_END, stream->id);
}

bool alr_stream_ended(const struct alr_stream *stream)
{
    assert(stream != NULL && stream->link != NULL);
    return stream->end_received && stream->part_left == 0;
}

/* Received packets. Each handler returns NULL or an error text that ends the connection. */

static const char *on_hello(struct alr_link *link, const struct alr_packet *packet, const uint8_t *content)
{
    if (link->hello_received) {
        return "The other side sent HELLO two times.";
    }
    link->hello_received = true;
    link->admitted = content[HELLO_ACCESS] == 1;
    link->compresses = link->compression && ((uint32_t)content[HELLO_FEATURES] & FEATURE_LZ4) != 0;
    /* A text that is not a version has no effect. See alr_release_newer. */
    const size_t length = packet->size - HELLO_FIXED_BYTES;
    if (length < sizeof link->version) {
        alr_copy(link->version, content + HELLO_FIXED_BYTES, length);
        link->version[length] = '\0';
    }
    return NULL;
}

static const char *on_open(struct alr_link *link, const struct alr_packet *packet, const uint8_t *content)
{
    static const struct alr_result too_many = {.status = ALR_STATUS_TOO_MANY,
                                               .text = "Too many requests run at the same time."};
    if (link->opens || packet->stream <= link->last_id) {
        return "The other side opened a wrong stream.";
    }
    link->last_id = packet->stream;
    struct alr_stream *stream = stream_new(link, packet->stream);
    if (stream == NULL) {
        return put_result(link, packet->stream, &too_many) ? NULL : "The output is full.";
    }
    return store(stream, packet, content);
}

static const char *on_stream_packet(struct alr_link *link, const struct alr_packet *packet,
                                    const uint8_t *content)
{
    struct alr_stream *stream = find(link, packet->stream);
    if (stream == NULL) {
        /* Packets for a finished stream can still be on the way. */
        return packet->stream <= link->last_id ? NULL : "A packet is for an unknown stream.";
    }
    switch (packet->type) {
    case ALR_PACKET_DATA:
        return stream->end_received || stream->has_result
                   ? "Data followed the end of a stream."
                   : store(stream, packet, content);
    case ALR_PACKET_END:
        stream->end_received = true;
        return NULL;
    case ALR_PACKET_WINDOW:
        if (alr_get_u32(content) > ALR_STREAM_WINDOW_BYTES - stream->send_credit) {
            return "The other side gave too much credit.";
        }
        stream->send_credit += alr_get_u32(content);
        return NULL;
    default:
        return "A packet has an unknown type.";
    }
}

static const char *on_result(struct alr_link *link, const struct alr_packet *packet, const uint8_t *content)
{
    if (!link->opens) {
        return "The other side sent a result for its own request.";
    }
    struct alr_stream *stream = find(link, packet->stream);
    if (stream == NULL || stream->has_result) {
        return "A result is for an unknown stream.";
    }
    const size_t length = packet->size - RESULT_FIXED_BYTES;
    stream->has_result = true;
    stream->cancel_due = false;
    stream->result.status = alr_get_u32(content);
    stream->result.code = alr_get_u32(content + 4);
    alr_copy(stream->result.text, content + RESULT_FIXED_BYTES, length);
    stream->result.text[length] = '\0';
    alr_safe_text(stream->result.text, ALR_SAFE_SENTENCE);
    if (stream->abandoned) {
        stream->link = NULL;
    }
    return NULL;
}

static const char *on_cancel(struct alr_link *link, const struct alr_packet *packet, const uint8_t *content)
{
    (void)content; /* This packet has no content. */
    if (link->opens) {
        return "The other side canceled a request that is not its own.";
    }
    struct alr_stream *stream = find(link, packet->stream);
    if (stream != NULL) {
        stream->canceled = true;
    }
    return NULL;
}

static const char *on_life_sign(struct alr_link *link, const struct alr_packet *packet,
                                const uint8_t *content)
{
    (void)content; /* These packets have no content. */
    if (packet->type == ALR_PACKET_PING) {
        link->pong_due = true;
    } else {
        link->pong_received = true;
    }
    return NULL;
}

typedef const char *(*packet_handler)(struct alr_link *, const struct alr_packet *, const uint8_t *);

static const packet_handler handlers[] = {
    [ALR_PACKET_HELLO] = on_hello,         [ALR_PACKET_OPEN] = on_open,
    [ALR_PACKET_DATA] = on_stream_packet,  [ALR_PACKET_END] = on_stream_packet,
    [ALR_PACKET_WINDOW] = on_stream_packet, [ALR_PACKET_RESULT] = on_result,
    [ALR_PACKET_CANCEL] = on_cancel,       [ALR_PACKET_PING] = on_life_sign,
    [ALR_PACKET_PONG] = on_life_sign,
};

/* A packet can cause a result as an answer, so it waits for space in the output. */
static bool can_receive(const struct alr_link *link)
{
    return link->error == NULL &&
           out_free(link) >= ALR_PACKET_HEADER_BYTES + RESULT_FIXED_BYTES + ALR_MAX_RESULT_TEXT_BYTES;
}

uint8_t *alr_link_space(struct alr_link *link, size_t *size)
{
    assert(link != NULL && size != NULL);
    alr_link_received(link, 0); /* Packets can wait there since the output was full. */
    *size = can_receive(link) ? sizeof link->in - link->in_used : 0;
    return link->in + link->in_used;
}

void alr_link_received(struct alr_link *link, size_t size)
{
    assert(link != NULL && size <= sizeof link->in - link->in_used);
    link->in_used += size;
    size_t start = 0;
    while (can_receive(link) && link->in_used - start >= ALR_PACKET_HEADER_BYTES) {
        struct alr_packet packet;
        const uint8_t *bytes = link->in + start;
        link->error = alr_packet_read(bytes, &packet);
        if (link->error != NULL) {
            break;
        }
        const size_t total = ALR_PACKET_HEADER_BYTES + (size_t)packet.size;
        if (link->in_used - start < total) {
            break;
        }
        if (!link->hello_received && packet.type != ALR_PACKET_HELLO) {
            link->error = "The other side did not start with HELLO.";
        } else if ((packet.flags & ALR_PACKET_LZ4) != 0 && !link->compression) {
            link->error = "The other side sent a compressed packet, but this side does not permit it.";
        } else {
            link->error = handlers[packet.type](link, &packet, bytes + ALR_PACKET_HEADER_BYTES);
        }
        start += total;
    }
    alr_move(link->in, link->in + start, link->in_used - start);
    link->in_used -= start;
}
