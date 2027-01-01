#include "link/local.h"

#include <assert.h>

/* The blocks that one connection moves before the other connections get their turn. */
enum { TURN_BLOCKS = 4 };

void alr_local_open(struct alr_local *local, struct alr_io *io, bool opens, struct alr_stream *pool,
                    size_t pool_size)
{
    alr_local_open_two(local, io, io, opens, pool, pool_size);
}

void alr_local_open_two(struct alr_local *local, struct alr_io *in, struct alr_io *out, bool opens,
                        struct alr_stream *pool, size_t pool_size)
{
    assert(local != NULL && in != NULL && out != NULL);
    local->io = in;
    local->out = out;
    alr_link_open(&local->link, opens, pool, pool_size);
    alr_link_hello(&local->link, true);
}

static bool receive(struct alr_local *local)
{
    size_t space = 0;
    size_t done = 0;
    uint8_t *bytes = alr_link_space(&local->link, &space);
    if (space == 0) {
        return false;
    }
    const enum alr_io_status status = alr_io_read(local->io, bytes, space, &done);
    if (status == ALR_IO_CLOSED) {
        local->link.error = alr_io_reason(local->io);
    }
    if (status != ALR_IO_OK) {
        return false;
    }
    alr_link_received(&local->link, done);
    return true;
}

static bool send_output(struct alr_local *local)
{
    size_t size = 0;
    size_t done = 0;
    const uint8_t *bytes = alr_link_output(&local->link, &size);
    if (size == 0) {
        return false;
    }
    const enum alr_io_status status = alr_io_write(local->out, bytes, size, &done);
    if (status == ALR_IO_CLOSED) {
        local->link.error = alr_io_reason(local->out);
    }
    alr_link_sent(&local->link, done);
    return done > 0;
}

bool alr_local_step(struct alr_local *local)
{
    assert(local != NULL && local->io != NULL);
    bool moved = false;
    bool more = true;
    for (int i = 0; more && i < TURN_BLOCKS && local->link.error == NULL; i++) {
        const bool received = receive(local);
        more = (local->link.error == NULL && send_output(local)) || received;
        moved = moved || more;
    }
    return moved;
}

bool alr_local_failed(const struct alr_local *local)
{
    return local->link.error != NULL;
}

bool alr_local_flushed(struct alr_local *local)
{
    size_t size = 0;
    (void)alr_link_output(&local->link, &size); /* Only the size is important. */
    return size == 0 && alr_io_flush(local->out) != ALR_IO_WAIT;
}

void alr_local_close(struct alr_local *local)
{
    assert(local != NULL && local->io != NULL);
    alr_link_close(&local->link);
    if (local->out != local->io) {
        alr_io_close(local->out);
    }
    alr_io_close(local->io);
    local->io = NULL;
    local->out = NULL;
}
