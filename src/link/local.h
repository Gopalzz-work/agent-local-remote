#ifndef ALR_LINK_LOCAL_H
#define ALR_LINK_LOCAL_H

/* A connection in one PC: packets on a local stream with no encryption. */

#include <stdbool.h>

#include "link/link.h"
#include "platform/io.h"

struct alr_local {
    struct alr_io *io; /* NULL: the connection is closed. */
    struct alr_io *out; /* For the other direction. Usually the same as <io>. */
    struct alr_link link;
};

/* Takes the stream. The CLI and the Script library open requests, and the Broker accepts them. */
void alr_local_open(struct alr_local *local, struct alr_io *io, bool opens, struct alr_stream *pool,
                    size_t pool_size);
/* The same with one stream for each direction, for example the standard streams of a process. */
void alr_local_open_two(struct alr_local *local, struct alr_io *in, struct alr_io *out, bool opens,
                        struct alr_stream *pool, size_t pool_size);
/* Moves bytes in both directions. Returns true if something moved. */
bool alr_local_step(struct alr_local *local);
/* The connection is lost, or a packet was wrong. The caller must close it. */
bool alr_local_failed(const struct alr_local *local);
/* The system has all bytes of this side. */
bool alr_local_flushed(struct alr_local *local);
void alr_local_close(struct alr_local *local);

#endif
