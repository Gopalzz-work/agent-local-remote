#include "network.h"

#include <arpa/inet.h>
#include <stdio.h>
#include <string.h>

#include "common/bytes.h"

enum { CONNECTIONS = 128, IPV4_START = 12 };

static struct alr_io connections[CONNECTIONS];
static bool closed;
struct alr_io *(*fuzz_connect_local)(void) = NULL;

void fuzz_network_closes(bool closes)
{
    closed = closes;
}

static struct alr_io *new_connection(enum fuzz_side side)
{
    for (size_t i = 0; i < CONNECTIONS; i++) {
        struct alr_io *io = &connections[i];
        if (!io->used) {
            io->used = true;
            io->waits = false;
            io->ended = false;
            io->stuck = false;
            io->started = false;
            io->side = side;
            io->stream = 0;
            io->reads = NULL;
            io->start = 0;
            io->end = 0;
            io->reply_size = 0;
            return io;
        }
    }
    return NULL;
}

struct alr_io *fuzz_connect(enum fuzz_side side)
{
    struct alr_io *io = new_connection(side);
    if (io != NULL) {
        io->waits = side == FUZZ_INCOMING;
    }
    return io;
}

struct alr_io *fuzz_connection(enum fuzz_side side, uint8_t number)
{
    struct alr_io *found[CONNECTIONS];
    size_t count = 0;
    for (size_t i = 0; i < CONNECTIONS; i++) {
        if (connections[i].used && connections[i].side == side) {
            found[count] = &connections[i];
            count++;
        }
    }
    return count == 0 ? NULL : found[number % count];
}

void fuzz_give(struct alr_io *io, const uint8_t *data, size_t size)
{
    alr_move(io->input, io->input + io->start, io->end - io->start);
    io->end -= io->start;
    io->start = 0;
    const size_t space = sizeof io->input - io->end;
    const size_t part = size < space ? size : space;
    alr_copy(io->input + io->end, data, part);
    io->end += part;
}

void fuzz_forget_replies(void)
{
    for (size_t i = 0; i < CONNECTIONS; i++) {
        connections[i].reply_size = 0;
    }
}

size_t fuzz_end_connections(void)
{
    size_t count = 0;
    for (size_t i = 0; i < CONNECTIONS; i++) {
        struct alr_io *io = &connections[i];
        if (io->used && io->side != FUZZ_LISTENER) {
            io->ended = true;
            io->stuck = false;
            count++;
        }
    }
    return count;
}

/* platform/io.h */

bool alr_io_start(void)
{
    return true;
}

bool alr_io_start_small(void)
{
    return true;
}

void alr_io_stop(void)
{
}

bool alr_io_address_read(const char *address, uint8_t bytes[ALR_IO_ADDRESS_BYTES])
{
    (void)memset(bytes, 0, ALR_IO_ADDRESS_BYTES); /* It returns its first argument. */
    return inet_pton(AF_INET, address, bytes + IPV4_START) == 1 || inet_pton(AF_INET6, address, bytes) == 1;
}

bool alr_io_address_standard(char *address, size_t size)
{
    uint8_t bytes[ALR_IO_ADDRESS_BYTES];
    return alr_io_address_read(address, bytes) && (strchr(address, ':') != NULL
                                                       ? inet_ntop(AF_INET6, bytes, address, (socklen_t)size)
                                                       : inet_ntop(AF_INET, bytes + IPV4_START, address, (socklen_t)size)) != NULL;
}

struct alr_io *alr_io_listen_tcp(const char *address, uint16_t port, uint16_t *actual)
{
    (void)address;
    *actual = port;
    return new_connection(FUZZ_LISTENER);
}

struct alr_io *alr_io_connect_tcp(const char *address, uint16_t port)
{
    (void)address;
    (void)port;
    return closed ? NULL : new_connection(FUZZ_OUTGOING);
}

struct alr_io *alr_io_listen_local(const char *folder, char *name, size_t size)
{
    (void)folder;
    const int length = snprintf(name, size, "local");
    return length > 0 && (size_t)length < size ? new_connection(FUZZ_LISTENER) : NULL;
}

struct alr_io *alr_io_connect_local(const char *name)
{
    (void)name;
    return fuzz_connect_local == NULL ? NULL : fuzz_connect_local();
}

struct alr_io *alr_io_open_stdin(void)
{
    return NULL;
}

struct alr_io *alr_io_accept(struct alr_io *listener)
{
    (void)listener;
    for (size_t i = 0; i < CONNECTIONS; i++) {
        if (connections[i].used && connections[i].waits) {
            connections[i].waits = false;
            return &connections[i];
        }
    }
    return NULL;
}

void alr_io_peer(const struct alr_io *io, uint8_t address[ALR_IO_ADDRESS_BYTES])
{
    (void)memset(address, 0, ALR_IO_ADDRESS_BYTES); /* It returns its first argument. */
    address[0] = (uint8_t)((io - connections) % 3); /* Three PCs. */
}

enum alr_io_status alr_io_connected(struct alr_io *io)
{
    (void)io;
    return ALR_IO_OK;
}

enum alr_io_status alr_io_read(struct alr_io *io, uint8_t *data, size_t size, size_t *done)
{
    const size_t ready = io->end - io->start;
    *done = size < ready ? size : ready;
    if (*done == 0) {
        return io->ended ? ALR_IO_CLOSED : ALR_IO_WAIT;
    }
    alr_copy(data, io->input + io->start, *done);
    io->start += *done;
    return ALR_IO_OK;
}

enum alr_io_status alr_io_write(struct alr_io *io, const uint8_t *data, size_t size, size_t *done)
{
    *done = 0;
    if (io->stuck) {
        return ALR_IO_WAIT;
    }
    const size_t space = sizeof io->reply - io->reply_size;
    const size_t part = size < space ? size : space;
    alr_copy(io->reply + io->reply_size, data, part);
    io->reply_size += part;
    if (io->reads != NULL) {
        io->reads(io, data, size);
    }
    *done = size;
    return ALR_IO_OK;
}

enum alr_io_status alr_io_flush(struct alr_io *io)
{
    return io->stuck ? ALR_IO_WAIT : ALR_IO_OK;
}

void alr_io_end(struct alr_io *io)
{
    (void)io;
}

const char *alr_io_reason(const struct alr_io *io)
{
    (void)io;
    return "The connection was closed.";
}

void alr_io_close(struct alr_io *io)
{
    io->used = false;
    io->waits = false;
}

void alr_io_wait(uint32_t timeout_ms)
{
    if (timeout_ms > 0) {
        fuzz_idle(timeout_ms);
    }
}
