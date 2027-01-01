#ifndef ALR_PLATFORM_IO_H
#define ALR_PLATFORM_IO_H

/* Byte streams that never block: TCP connections, local connections in one PC, and the standard
 * streams of a process (platform/process.h).
 *
 * An event loop calls each function until it returns WAIT, and then calls alr_io_wait. That call
 * returns when one of the functions that returned WAIT can continue. All memory is in this module. */

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

enum alr_io_status {
    ALR_IO_OK,
    ALR_IO_WAIT,
    /* The other side closed the stream, or it is lost. alr_io_reason explains it. */
    ALR_IO_CLOSED
};

/* An IPv6 address, or an IPv4 address in the form ::ffff:a.b.c.d. */
#define ALR_IO_ADDRESS_BYTES 16U

struct alr_io;

/* Two sizes: up to ALR_MAX_IO streams, or up to ALR_SMALL_IO for a program with only a few of them. After
 * alr_io_stop, a program can start it again. It then has the size of its first start. */
bool alr_io_start(void);
bool alr_io_start_small(void);
void alr_io_stop(void);

/* Changes a numeric IPv4 or IPv6 address to its standard form. An IPv4 address in IPv6 form gets the IPv4
 * form. Returns false if it is not a numeric address. */
bool alr_io_address_standard(char *address, size_t size);
/* The bytes of a numeric address. */
bool alr_io_address_read(const char *address, uint8_t bytes[ALR_IO_ADDRESS_BYTES]);

/* These functions return NULL if the stream is not possible or if all ALR_MAX_IO streams are in use.
 * With port 0 the system selects a port. <actual> gets the port. */
struct alr_io *alr_io_listen_tcp(const char *address, uint16_t port, uint16_t *actual);
struct alr_io *alr_io_connect_tcp(const char *address, uint16_t port);

/* A local connection works only between processes of the same user account. The system gets a new
 * name for each listener. <folder> must be a private folder. */
struct alr_io *alr_io_listen_local(const char *folder, char *name, size_t size);
struct alr_io *alr_io_connect_local(const char *name);

/* The standard input of this program, for one call. NULL if there is none. */
struct alr_io *alr_io_open_stdin(void);

/* The standard input and output of a process that alr_process_start started with <self>. They belong to this process only.
 * False: another program started it. */
bool alr_io_open_standard(struct alr_io **in, struct alr_io **out);

/* Returns NULL if no new connection waits. A TCP connection from an address outside the local network is
 * closed immediately, and the caller never gets it. */
struct alr_io *alr_io_accept(struct alr_io *listener);
/* The address of the other side of a TCP connection that this side accepted. */
void alr_io_peer(const struct alr_io *io, uint8_t address[ALR_IO_ADDRESS_BYTES]);

/* OK after a new connection is complete. */
enum alr_io_status alr_io_connected(struct alr_io *io);

/* <done> is more than 0 only with OK. */
enum alr_io_status alr_io_read(struct alr_io *io, uint8_t *data, size_t size, size_t *done);
enum alr_io_status alr_io_write(struct alr_io *io, const uint8_t *data, size_t size, size_t *done);
/* OK after the system has all written bytes. alr_io_close can destroy bytes before that. */
enum alr_io_status alr_io_flush(struct alr_io *io);
/* Tells the other side of a TCP connection that no more bytes follow. Flush first. */
void alr_io_end(struct alr_io *io);

const char *alr_io_reason(const struct alr_io *io);
void alr_io_close(struct alr_io *io);

void alr_io_wait(uint32_t timeout_ms);

#endif
