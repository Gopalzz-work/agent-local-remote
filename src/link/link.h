#ifndef ALR_LINK_LINK_H
#define ALR_LINK_LINK_H

/* Many streams on one connection. This module changes packets into streams and back. It has no
 * network code: the caller moves the bytes with alr_link_space, alr_link_received, alr_link_output
 * and alr_link_sent.
 *
 * One side opens streams, and the other side accepts them. A stream is one request: OPEN, then DATA in
 * both directions at the same time, then one RESULT from the side that accepted it.
 *
 * Flow control: each side can have ALR_STREAM_WINDOW_BYTES of data on the way in one stream. So a
 * stream that nobody reads never stops the other streams. */

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#include "common/limits.h"
#include "common/operations.h"
#include "link/compress.h"
#include "link/packet.h"

struct alr_link;

/* Use the functions below, not the members. */
struct alr_stream {
    struct alr_link *link; /* NULL: this entry is free. */
    size_t start;
    size_t used;
    uint32_t id;
    uint32_t send_credit;    /* Bytes that this side can still send. */
    uint32_t receive_credit; /* Bytes that the other side can still send. */
    uint32_t returned;       /* Bytes that were read, but the other side does not know it. */
    uint32_t part_left;      /* Unread bytes of the first part in <data>. */
    struct alr_result result;
    bool taken;     /* The program has it. */
    bool abandoned; /* The program does not want it. It waits for the result. */
    bool end_received;
    bool cancel_due;
    bool canceled;
    bool has_result;
    uint8_t part_channel;
    struct alr_compressor compressor;
    uint8_t data[ALR_STREAM_WINDOW_BYTES];
};

struct alr_link {
    struct alr_stream *pool;
    size_t pool_size;
    size_t stream_limit;
    bool opens;            /* This side opens the streams. */
    bool hello_received;
    bool admitted;         /* The other side said that it knows this side. */
    bool compression;      /* This side can send and receive compressed packets. */
    bool compresses;       /* The other side can read them too, so this side sends them. */
    bool pong_due;
    bool pong_received;
    char version[ALR_MAX_VERSION_BYTES]; /* Of the other side, after its HELLO. "": it sent none. */
    uint32_t last_id;
    const char *error;     /* Not NULL: the connection cannot continue. */
    size_t in_used;
    size_t out_start;
    size_t out_end;
    uint8_t in[ALR_PACKET_HEADER_BYTES + ALR_BLOCK_BYTES];
    uint8_t out[ALR_LINK_OUT_BYTES];
};

/* A part of the received data of one stream. */
struct alr_chunk {
    uint8_t channel;
    const uint8_t *data;
    size_t size;
};

/* All links of a program can use the same pool. The memory of <pool> starts with zeros. */
void alr_link_open(struct alr_link *link, bool opens, struct alr_stream *pool, size_t pool_size);
/* This link can use the full pool, and not only ALR_MAX_STREAMS_PER_LINK. Both sides must call it. */
void alr_link_use_pool(struct alr_link *link);
/* Frees all streams of the link. */
void alr_link_close(struct alr_link *link);

/* Without this call, the link sends no compressed packet and refuses each one that it receives. Call it before
 * alr_link_hello. HELLO tells it to the other side. An older version does not say that it can read compressed
 * packets, so it never gets one. */
void alr_link_allow_compression(struct alr_link *link);
/* The first packet of each side. <admit> tells the other side if this side knows it. */
void alr_link_hello(struct alr_link *link, bool admit);
void alr_link_ping(struct alr_link *link);

/* The transport. Space of 0 bytes means that the output must move first. */
uint8_t *alr_link_space(struct alr_link *link, size_t *size);
void alr_link_received(struct alr_link *link, size_t size);
const uint8_t *alr_link_output(struct alr_link *link, size_t *size);
void alr_link_sent(struct alr_link *link, size_t size);

/* The side that opens. NULL means that there is no free stream or no space at this time.
 * <content> starts with the operation. */
struct alr_stream *alr_stream_open(struct alr_link *link, const uint8_t *content, size_t size);
/* Stops the operation if it still runs. The stream is not valid after this call. */
void alr_stream_release(struct alr_stream *stream);
/* NULL until the result is here and all data was read. */
const struct alr_result *alr_stream_result(const struct alr_stream *stream);
/* Asks the other side to stop. A result still follows. */
void alr_stream_cancel(struct alr_stream *stream);

/* The side that accepts. NULL means that there is no new stream. The first chunk of the stream is the
 * full content of the OPEN packet. */
struct alr_stream *alr_stream_accept(struct alr_link *link);
bool alr_stream_canceled(const struct alr_stream *stream);
/* Sends the result. After true, the stream is not valid. After false, try again later. */
bool alr_stream_finish(struct alr_stream *stream, const struct alr_result *result);

/* Both sides. */
bool alr_stream_peek(const struct alr_stream *stream, struct alr_chunk *chunk);
void alr_stream_consume(struct alr_stream *stream, size_t size);
/* Returns the number of bytes that were taken: 0, or the smaller one of <size> and ALR_BLOCK_BYTES.
 * After 0, try again later. */
size_t alr_stream_send(struct alr_stream *stream, uint8_t channel, const uint8_t *data, size_t size);
/* No more data follows from this side. After false, try again later. */
bool alr_stream_end(struct alr_stream *stream);
/* The other side sends no more data, and all data was read. */
bool alr_stream_ended(const struct alr_stream *stream);

#endif
