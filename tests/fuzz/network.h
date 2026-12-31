#ifndef ALR_FUZZ_NETWORK_H
#define ALR_FUZZ_NETWORK_H

/* A network in memory. It takes the place of platform/io.h (network.c) and, for most fuzz tests, of tls/tls.h
 * (plain_tls.c). A fuzz test gives the bytes of the other side. */

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#include "common/limits.h"
#include "platform/io.h"

enum fuzz_side {
    FUZZ_LISTENER,
    FUZZ_INCOMING, /* The other side made this connection. */
    FUZZ_OUTGOING, /* The program made it. */
    FUZZ_PIPE      /* From another process on the same PC. */
};

enum { FUZZ_INPUT_BYTES = 131072, FUZZ_REPLY_BYTES = 32768 };

struct alr_io {
    bool used;
    bool waits;     /* The program did not accept it yet. */
    bool ended;     /* The other side sends no more bytes. */
    bool stuck;     /* The other side does not read. */
    bool started;   /* For the fuzz test: the first bytes were sent. */
    enum fuzz_side side;
    uint32_t stream; /* For the fuzz test: the number of the last stream. */
    /* The program wrote these bytes. NULL: nothing reads them. */
    void (*reads)(struct alr_io *io, const uint8_t *data, size_t size);
    size_t start;
    size_t end;
    size_t reply_size; /* The first bytes that the program wrote since fuzz_forget_replies. */
    uint8_t input[FUZZ_INPUT_BYTES];
    uint8_t reply[FUZZ_REPLY_BYTES];
};

/* From now on, alr_io_connect_tcp fails, so that an old connection never comes back. */
void fuzz_network_closes(bool closes);

/* A new connection that waits for alr_io_accept, or a stream with FUZZ_PIPE. NULL: too many. */
struct alr_io *fuzz_connect(enum fuzz_side side);
/* Makes the connection for alr_io_connect_local. NULL: there is no other process. */
extern struct alr_io *(*fuzz_connect_local)(void);
/* One of the connections of this kind. NULL: there is none. */
struct alr_io *fuzz_connection(enum fuzz_side side, uint8_t number);
/* Bytes from the other side. Bytes that do not fit are lost. */
void fuzz_give(struct alr_io *io, const uint8_t *data, size_t size);
void fuzz_forget_replies(void);
/* The other side closes all connections. Returns how many the program still uses. */
size_t fuzz_end_connections(void);

/* The program has nothing to do. The fuzz test gives it more input, or waits for the next one. */
void fuzz_idle(uint32_t time_ms);

/* plain_tls.c: a connection starts with one byte. */
enum {
    FUZZ_KEY_MASK = 3, /* The key of the other side. */
    FUZZ_HELLO = 0x10, /* For the fuzz test: a correct HELLO follows. */
    FUZZ_BROKEN = 0x40, /* The handshake fails. */
    FUZZ_LOGIN = 0x80
};
void fuzz_key(uint8_t number, uint8_t *id);
/* True: this key has, or can get, access in this input. */
extern bool fuzz_key_has_access[FUZZ_KEY_MASK + 1];

#endif
