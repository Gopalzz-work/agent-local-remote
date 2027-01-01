#include "platform/io.h"

#include <assert.h>
#include <errno.h>
#include <fcntl.h>
#include <netdb.h>
#include <netinet/in.h>
#include <netinet/tcp.h>
#include <poll.h>
#include <signal.h>
#include <stdio.h>
#include <string.h>
#include <sys/socket.h>
#include <sys/stat.h>
#include <sys/un.h>
#include <time.h>
#include <unistd.h>

#include "common/bytes.h"
#include "common/limits.h"
#include "platform/files.h"
#include "platform/linux_common.h"
#include "platform/network.h"

struct alr_io {
    bool used;
    bool local;
    bool file; /* A pipe or a file, not a socket. */
    bool connecting;
    int descriptor;
    int error;
    /* The poll events of the last call that returned WAIT. */
    short wants;
    uint8_t peer[ALR_IO_ADDRESS_BYTES];
};

static struct alr_io streams[ALR_MAX_IO];

bool alr_io_start(void)
{
    return true;
}

bool alr_io_start_small(void)
{
    return true; /* A stream needs very little memory here. */
}

void alr_io_stop(void)
{
    for (size_t i = 0; i < ALR_MAX_IO; i++) {
        if (streams[i].used) {
            alr_io_close(&streams[i]);
        }
    }
}

/* Takes the descriptor in each case. */
static struct alr_io *stream_new(int descriptor, bool local)
{
    if (descriptor == -1) {
        return NULL;
    }
    for (size_t i = 0; i < ALR_MAX_IO; i++) {
        if (!streams[i].used) {
            streams[i] = (struct alr_io){.used = true, .local = local, .descriptor = descriptor};
            return &streams[i];
        }
    }
    (void)close(descriptor); /* No byte was sent on it. */
    return NULL;
}

struct alr_io *alr_linux_stream(int descriptor)
{
    struct alr_io *io = stream_new(descriptor, true);
    if (io != NULL) {
        io->file = true;
    }
    return io;
}

struct alr_io *alr_io_open_stdin(void)
{
    return alr_linux_stream(fcntl(STDIN_FILENO, F_DUPFD_CLOEXEC, STDERR_FILENO + 1));
}

bool alr_io_open_standard(struct alr_io **in, struct alr_io **out)
{
    struct stat data;
    /* A write after the end of the other side must give an error, so that this process can clean up. */
    if (signal(SIGPIPE, SIG_IGN) == SIG_ERR || fstat(STDOUT_FILENO, &data) != 0 || !S_ISFIFO(data.st_mode) ||
        fcntl(STDOUT_FILENO, F_SETFL, O_NONBLOCK) != 0) {
        return false;
    }
    *in = alr_linux_stream(STDIN_FILENO);
    *out = alr_linux_stream(STDOUT_FILENO);
    return *in != NULL && *out != NULL;
}

static struct addrinfo *resolve(const char *address, uint16_t port)
{
    char service[8];
    const int length = snprintf(service, sizeof service, "%u", (unsigned int)port);
    const struct addrinfo hints = {.ai_family = AF_UNSPEC,
                                   .ai_socktype = SOCK_STREAM,
                                   .ai_flags = AI_NUMERICHOST | AI_NUMERICSERV | AI_PASSIVE};
    struct addrinfo *result = NULL;
    if (length <= 0 || getaddrinfo(address, service, &hints, &result) != 0) {
        return NULL;
    }
    return result;
}

bool alr_io_address_standard(char *address, size_t size)
{
    static const char mapped[] = "::ffff:";
    char text[NI_MAXHOST];
    struct addrinfo *result = resolve(address, 1);
    if (result == NULL) {
        return false;
    }
    const bool read = getnameinfo(result->ai_addr, (socklen_t)result->ai_addrlen, text, sizeof text, NULL, 0,
                                  NI_NUMERICHOST) == 0;
    freeaddrinfo(result);
    if (!read) {
        return false;
    }
    const bool ip4 = strncmp(text, mapped, sizeof mapped - 1) == 0 && strchr(text, '.') != NULL;
    const int length = snprintf(address, size, "%s", ip4 ? text + sizeof mapped - 1 : text);
    return length > 0 && (size_t)length < size;
}

/* Returns false for an address that is not IPv4 or IPv6. */
static bool address_bytes(const struct sockaddr *any, uint8_t bytes[ALR_IO_ADDRESS_BYTES])
{
    if (any->sa_family == AF_INET) {
        struct sockaddr_in ip4;
        alr_copy(&ip4, any, sizeof ip4);
        alr_network_from_ip4((const uint8_t *)&ip4.sin_addr, bytes);
        return true;
    }
    if (any->sa_family == AF_INET6) {
        struct sockaddr_in6 ip6;
        alr_copy(&ip6, any, sizeof ip6);
        alr_copy(bytes, ip6.sin6_addr.s6_addr, ALR_IO_ADDRESS_BYTES);
        return true;
    }
    return false;
}

bool alr_io_address_read(const char *address, uint8_t bytes[ALR_IO_ADDRESS_BYTES])
{
    struct addrinfo *result = resolve(address, 1);
    if (result == NULL) {
        return false;
    }
    const bool known = address_bytes(result->ai_addr, bytes);
    freeaddrinfo(result);
    return known;
}

/* Finds and checks the address of the other side. */
static bool peer_local(struct alr_io *io)
{
    struct sockaddr_storage peer = {0};
    socklen_t size = sizeof peer;
    return getpeername(io->descriptor, (struct sockaddr *)&peer, &size) == 0 &&
           address_bytes((const struct sockaddr *)&peer, io->peer) && alr_network_local(io->peer);
}

void alr_io_peer(const struct alr_io *io, uint8_t address[ALR_IO_ADDRESS_BYTES])
{
    assert(io != NULL && address != NULL);
    alr_copy(address, io->peer, ALR_IO_ADDRESS_BYTES);
}

static bool set_option(int descriptor, int level, int option)
{
    const int on = 1;
    return setsockopt(descriptor, level, option, &on, sizeof on) == 0;
}

static uint16_t port_of(int descriptor)
{
    union {
        struct sockaddr any;
        struct sockaddr_in ip4;
        struct sockaddr_in6 ip6;
    } address = {.ip6 = {.sin6_family = AF_UNSPEC}};
    socklen_t size = sizeof address;
    if (getsockname(descriptor, &address.any, &size) != 0) {
        return 0;
    }
    return ntohs(address.any.sa_family == AF_INET6 ? address.ip6.sin6_port : address.ip4.sin_port);
}

struct alr_io *alr_io_listen_tcp(const char *address, uint16_t port, uint16_t *actual)
{
    struct addrinfo *info = resolve(address, port);
    if (info == NULL) {
        return NULL;
    }
    const int listener = socket(info->ai_family, SOCK_STREAM | SOCK_NONBLOCK | SOCK_CLOEXEC, 0);
    const bool ready = listener != -1 && set_option(listener, SOL_SOCKET, SO_REUSEADDR) &&
                       bind(listener, info->ai_addr, info->ai_addrlen) == 0 &&
                       listen(listener, SOMAXCONN) == 0;
    freeaddrinfo(info);
    if (!ready) {
        if (listener != -1) {
            (void)close(listener); /* It was never in use. */
        }
        return NULL;
    }
    *actual = port_of(listener);
    return stream_new(listener, false);
}

struct alr_io *alr_io_connect_tcp(const char *address, uint16_t port)
{
    struct addrinfo *info = resolve(address, port);
    if (info == NULL) {
        return NULL;
    }
    struct alr_io *io =
        stream_new(socket(info->ai_family, SOCK_STREAM | SOCK_NONBLOCK | SOCK_CLOEXEC, 0), false);
    if (io != NULL) {
        io->connecting = true;
        if (!set_option(io->descriptor, IPPROTO_TCP, TCP_NODELAY) ||
            (connect(io->descriptor, info->ai_addr, info->ai_addrlen) != 0 && errno != EINPROGRESS)) {
            io->error = errno;
        }
    }
    freeaddrinfo(info);
    return io;
}

static bool local_address(const char *path, struct sockaddr_un *address)
{
    const size_t length = strlen(path);
    *address = (struct sockaddr_un){.sun_family = AF_UNIX};
    if (length == 0 || length >= sizeof address->sun_path) {
        return false;
    }
    alr_copy(address->sun_path, path, length + 1);
    return true;
}

struct alr_io *alr_io_listen_local(const char *folder, char *name, size_t size)
{
    struct sockaddr_un address;
    if (!alr_path_join(folder, "broker.sock", name, size) || !local_address(name, &address) ||
        !alr_file_remove(name)) {
        return NULL;
    }
    const int listener = socket(AF_UNIX, SOCK_STREAM | SOCK_NONBLOCK | SOCK_CLOEXEC, 0);
    if (listener == -1) {
        return NULL;
    }
    const mode_t old = umask(S_IRWXG | S_IRWXO);
    const bool bound = bind(listener, (const struct sockaddr *)&address, sizeof address) == 0;
    (void)umask(old); /* It returns the mask that this function set. */
    if (!bound || listen(listener, SOMAXCONN) != 0) {
        (void)close(listener); /* It was never in use. */
        return NULL;
    }
    return stream_new(listener, true);
}

/* The file permissions are the first check. This check also refuses root. */
static bool same_user(int descriptor)
{
    struct ucred peer = {0};
    socklen_t size = sizeof peer;
    return getsockopt(descriptor, SOL_SOCKET, SO_PEERCRED, &peer, &size) == 0 && size == sizeof peer &&
           peer.uid == geteuid();
}

struct alr_io *alr_io_connect_local(const char *name)
{
    struct sockaddr_un address;
    if (!local_address(name, &address)) {
        return NULL;
    }
    const int descriptor = socket(AF_UNIX, SOCK_STREAM | SOCK_NONBLOCK | SOCK_CLOEXEC, 0);
    if (descriptor == -1) {
        return NULL;
    }
    if (connect(descriptor, (const struct sockaddr *)&address, sizeof address) != 0 ||
        !same_user(descriptor)) {
        (void)close(descriptor); /* It was never in use. */
        return NULL;
    }
    return stream_new(descriptor, true);
}

struct alr_io *alr_io_accept(struct alr_io *listener)
{
    assert(listener != NULL && listener->used);
    const int descriptor = accept4(listener->descriptor, NULL, NULL, SOCK_NONBLOCK | SOCK_CLOEXEC);
    if (descriptor == -1) {
        listener->wants = POLLIN;
        return NULL;
    }
    if (listener->local ? !same_user(descriptor) : !set_option(descriptor, IPPROTO_TCP, TCP_NODELAY)) {
        (void)close(descriptor); /* The other side is refused. */
        listener->wants = POLLIN;
        return NULL;
    }
    struct alr_io *io = stream_new(descriptor, listener->local);
    if (io != NULL && !io->local && !peer_local(io)) {
        alr_io_close(io);
        listener->wants = POLLIN;
        return NULL;
    }
    return io;
}

enum alr_io_status alr_io_connected(struct alr_io *io)
{
    assert(io != NULL && io->used);
    if (io->error != 0) {
        return ALR_IO_CLOSED;
    }
    if (!io->connecting) {
        return ALR_IO_OK;
    }
    struct pollfd state = {.fd = io->descriptor, .events = POLLOUT};
    if (poll(&state, 1, 0) != 1) {
        io->wants = (short)(io->wants | POLLOUT);
        return ALR_IO_WAIT;
    }
    socklen_t size = sizeof io->error;
    if (getsockopt(io->descriptor, SOL_SOCKET, SO_ERROR, &io->error, &size) != 0) {
        io->error = errno;
    }
    io->connecting = false;
    return io->error == 0 ? ALR_IO_OK : ALR_IO_CLOSED;
}

static enum alr_io_status status_of(struct alr_io *io, ssize_t result, short event, size_t *done)
{
    if (result > 0) {
        *done = (size_t)result;
        return ALR_IO_OK;
    }
    if (result < 0 && (errno == EAGAIN || errno == EWOULDBLOCK || errno == EINTR)) {
        io->wants = (short)(io->wants | event);
        return ALR_IO_WAIT;
    }
    /* A read of 0 bytes is the end. Bytes for the other side are still possible after it. */
    if (result < 0) {
        io->error = errno;
    }
    return ALR_IO_CLOSED;
}

enum alr_io_status alr_io_read(struct alr_io *io, uint8_t *data, size_t size, size_t *done)
{
    assert(data != NULL && size > 0 && done != NULL);
    *done = 0;
    const enum alr_io_status status = alr_io_connected(io);
    if (status != ALR_IO_OK) {
        return status;
    }
    if (!io->file) {
        return status_of(io, recv(io->descriptor, data, size, 0), POLLIN, done);
    }
    /* Other programs can share stdin, so this program cannot change it to a mode that never blocks. */
    struct pollfd state = {.fd = io->descriptor, .events = POLLIN};
    if (poll(&state, 1, 0) != 1) {
        io->wants = (short)(io->wants | POLLIN);
        return ALR_IO_WAIT;
    }
    return status_of(io, read(io->descriptor, data, size), POLLIN, done);
}

enum alr_io_status alr_io_write(struct alr_io *io, const uint8_t *data, size_t size, size_t *done)
{
    assert(data != NULL && size > 0 && done != NULL);
    *done = 0;
    const enum alr_io_status status = alr_io_connected(io);
    if (status != ALR_IO_OK) {
        return status;
    }
    const ssize_t result =
        io->file ? write(io->descriptor, data, size) : send(io->descriptor, data, size, MSG_NOSIGNAL);
    return status_of(io, result, POLLOUT, done);
}

enum alr_io_status alr_io_flush(struct alr_io *io)
{
    /* The kernel owns each byte after alr_io_write. */
    return alr_io_connected(io);
}

void alr_io_end(struct alr_io *io)
{
    assert(io != NULL && io->used);
    if (!io->local) {
        (void)shutdown(io->descriptor, SHUT_WR); /* It fails only for a connection that is lost. */
    }
}

const char *alr_io_reason(const struct alr_io *io)
{
    assert(io != NULL && io->used);
    switch (io->error) {
    case ECONNREFUSED:
        return "No program listens on this port.";
    case ENETUNREACH:
    case EHOSTUNREACH:
    case ETIMEDOUT:
        return "The address is not reachable.";
    default:
        return "The connection was lost.";
    }
}

void alr_io_close(struct alr_io *io)
{
    assert(io != NULL && io->used);
    (void)close(io->descriptor); /* The caller used alr_io_flush if the last bytes are important. */
    *io = (struct alr_io){.used = false, .descriptor = -1};
}

void alr_io_wait(uint32_t timeout_ms)
{
    struct pollfd polled[ALR_MAX_IO];
    nfds_t count = 0;
    for (size_t i = 0; i < ALR_MAX_IO; i++) {
        if (streams[i].used && streams[i].wants != 0) {
            polled[count] = (struct pollfd){.fd = streams[i].descriptor, .events = streams[i].wants};
            count++;
        }
        streams[i].wants = 0;
    }
    const struct timespec limit = {.tv_sec = (time_t)(timeout_ms / 1000U),
                                   .tv_nsec = (long)(timeout_ms % 1000U) * 1000000L};
    /* process_linux.c blocks SIGCHLD at all other times. So the end of a process is never missed: it
     * waits for this call and ends it. */
    sigset_t mask;
    const bool known = pthread_sigmask(SIG_SETMASK, NULL, &mask) == 0 && sigdelset(&mask, SIGCHLD) == 0;
    /* After an error the event loop tries each stream again, and that call reports the problem. */
    if (ppoll(polled, count, &limit, known ? &mask : NULL) == -1 && errno == EINTR) {
        alr_linux_collect();
    }
}
