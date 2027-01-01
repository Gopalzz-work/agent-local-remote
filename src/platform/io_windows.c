#include "platform/io.h"

#include <assert.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "common/bytes.h"
#include "platform/memory.h"
#include "platform/windows_common.h"

#include <bcrypt.h>
#include <mswsock.h>
#include <ws2tcpip.h>

#include "platform/network.h"
#include "platform/platform.h"

/* Windows can wait for many streams only when each transfer runs in the background. So each stream
 * has one buffer for the read and one for the write that Windows does now. When a transfer ends,
 * Windows puts it into <completions>, and pump() handles it. */

enum kind {
    FREE,
    SOCKET_STREAM,
    PIPE_STREAM,
    SOCKET_LISTENER,
    PIPE_LISTENER,
    /* It is closed, but Windows did not report the end of a transfer. Windows can still write into the buffers, so
     * nothing uses this place until the report comes. */
    UNREPORTED
};

/* AcceptEx needs this space for each of the two addresses. */
enum { WAKE_KEY = 1, ACCEPT_ADDRESS_BYTES = sizeof(struct sockaddr_storage) + 16, PIPE_NAME_CHARS = 64, NAME_BYTES = 16 };

struct transfer {
    OVERLAPPED overlapped; /* It must be first, because Windows gives its address back. */
    struct alr_io *io;
    bool busy;
};

struct alr_io {
    enum kind kind;
    HANDLE pipe;
    SOCKET socket;
    struct transfer in; /* Also the start of a connection. */
    struct transfer out;
    bool opening;
    bool accepted; /* This side listened for the connection. */
    bool check_user;
    bool ended;
    DWORD error;
    size_t in_start;
    size_t in_end;
    uint8_t peer[ALR_IO_ADDRESS_BYTES];
    uint8_t in_data[ALR_IO_BUFFER_BYTES];
    uint8_t out_data[ALR_IO_BUFFER_BYTES];
};

/* The new connections of a listener. */
struct backlog {
    struct alr_io *listener;
    struct alr_io *waiting[ALR_IO_BACKLOG];
    int family;
    wchar_t name[PIPE_NAME_CHARS];
};

/* One listener for each program. */
static struct backlog backlogs[2];
static struct alr_io *streams;
static size_t stream_count;
static HANDLE completions;
/* pump() handled a transfer outside alr_io_wait. */
static bool news;

static bool start(size_t count)
{
    WSADATA data;
    /* Some programs start this module a second time. The memory of the first start sets the number of streams. */
    if (streams == NULL) {
        streams = alr_start_memory(count, sizeof *streams);
        stream_count = count;
    }
    if (streams == NULL || WSAStartup(MAKEWORD(2, 2), &data) != 0) {
        return false;
    }
    completions = CreateIoCompletionPort(INVALID_HANDLE_VALUE, NULL, 0, 1);
    return completions != NULL;
}

bool alr_io_start(void)
{
    return start(ALR_MAX_IO);
}

bool alr_io_start_small(void)
{
    return start(ALR_SMALL_IO);
}

void alr_io_stop(void)
{
    for (size_t i = 0; i < stream_count; i++) {
        if (streams[i].kind == SOCKET_LISTENER || streams[i].kind == PIPE_LISTENER) {
            alr_io_close(&streams[i]);
        }
    }
    for (size_t i = 0; i < stream_count; i++) {
        if (streams[i].kind != FREE && streams[i].kind != UNREPORTED) {
            alr_io_close(&streams[i]);
        }
    }
    (void)CloseHandle(completions); /* The process ends now. */
    completions = NULL;
    (void)WSACleanup(); /* As above. */
}

static struct alr_io *stream_new(enum kind kind)
{
    for (size_t i = 0; i < stream_count; i++) {
        struct alr_io *io = &streams[i];
        if (io->kind == FREE) {
            io->kind = kind;
            io->pipe = INVALID_HANDLE_VALUE;
            io->socket = INVALID_SOCKET;
            io->in = (struct transfer){.io = io};
            io->out = (struct transfer){.io = io};
            io->opening = false;
            io->accepted = false;
            io->check_user = false;
            io->ended = false;
            io->error = 0;
            io->in_start = 0;
            io->in_end = 0;
            return io;
        }
    }
    return NULL;
}

/* After AcceptEx and ConnectEx a socket needs one more step before all functions work on it. */
static void finish_opening(struct alr_io *io)
{
    io->opening = false;
    if (io->kind != SOCKET_STREAM || io->error != 0) {
        return;
    }
    int result = 0;
    if (io->accepted) {
        const SOCKET listener = backlogs[0].listener == NULL ? INVALID_SOCKET : backlogs[0].listener->socket;
        result = setsockopt(io->socket, SOL_SOCKET, SO_UPDATE_ACCEPT_CONTEXT, (const char *)&listener,
                            sizeof listener);
    } else {
        result = setsockopt(io->socket, SOL_SOCKET, SO_UPDATE_CONNECT_CONTEXT, NULL, 0);
    }
    if (result != 0) {
        io->error = (DWORD)WSAGetLastError();
    }
}

static void complete(struct transfer *transfer, DWORD bytes, DWORD error)
{
    struct alr_io *io = transfer->io;
    transfer->busy = false;
    if (io->kind == UNREPORTED) {
        io->kind = io->in.busy || io->out.busy ? UNREPORTED : FREE;
        return;
    }
    if (error != 0) {
        io->error = error;
    }
    if (transfer == &io->out) {
        return;
    }
    if (io->opening) {
        finish_opening(io);
        return;
    }
    io->in_start = 0;
    io->in_end = error == 0 ? bytes : 0;
    if (error == 0 && bytes == 0 && io->kind == SOCKET_STREAM) {
        io->ended = true;
    }
}

/* Handles one completed transfer. Returns false if none completed in time. */
static bool pump(DWORD timeout_ms)
{
    DWORD bytes = 0;
    ULONG_PTR key = 0;
    OVERLAPPED *overlapped = NULL;
    const BOOL good = GetQueuedCompletionStatus(completions, &bytes, &key, &overlapped, timeout_ms);
    if (overlapped == NULL) {
        return good && key == WAKE_KEY;
    }
    complete((struct transfer *)(void *)overlapped, bytes, good ? 0 : GetLastError());
    return true;
}

/* Windows accepts a socket as a file handle, but C has two types for them. */
static HANDLE handle_of(SOCKET socket)
{
    const union {
        SOCKET socket;
        HANDLE handle;
    } same = {.socket = socket};
    return same.handle;
}

static void close_stream(struct alr_io *io)
{
    if (io->socket != INVALID_SOCKET) {
        (void)CancelIoEx(handle_of(io->socket), NULL); /* It fails if no transfer runs. */
        (void)closesocket(io->socket);              /* The caller used alr_io_flush for the last bytes. */
    }
    if (io->pipe != INVALID_HANDLE_VALUE) {
        (void)CancelIoEx(io->pipe, NULL); /* It fails if no transfer runs. */
        (void)CloseHandle(io->pipe);      /* The caller used alr_io_flush for the last bytes. */
    }
    /* Windows uses the buffers until each canceled transfer is reported. This usually takes no time. */
    const uint64_t end = alr_platform_now_ms() + ALR_CANCEL_MS;
    for (uint64_t now = end - ALR_CANCEL_MS; (io->in.busy || io->out.busy) && now < end; now = alr_platform_now_ms()) {
        news = pump((DWORD)(end - now)) || news;
    }
    io->kind = io->in.busy || io->out.busy ? UNREPORTED : FREE;
}

/* <started> is the result of the function that started the transfer. */
static void begun(struct transfer *transfer, bool started, DWORD error)
{
    transfer->busy = started || error == ERROR_IO_PENDING;
    if (!transfer->busy) {
        transfer->io->error = error;
        if (transfer == &transfer->io->in && transfer->io->opening) {
            transfer->io->opening = false;
        }
    }
}

/* Addresses. */

static ADDRINFOA *resolve(const char *address, uint16_t port)
{
    char service[8];
    const int length = snprintf(service, sizeof service, "%u", (unsigned int)port);
    const ADDRINFOA hints = {.ai_family = AF_UNSPEC,
                             .ai_socktype = SOCK_STREAM,
                             .ai_flags = AI_NUMERICHOST | AI_NUMERICSERV | AI_PASSIVE};
    ADDRINFOA *result = NULL;
    if (length <= 0 || getaddrinfo(address, service, &hints, &result) != 0) {
        return NULL;
    }
    return result;
}

bool alr_io_address_standard(char *address, size_t size)
{
    static const char mapped[] = "::ffff:";
    char text[NI_MAXHOST];
    ADDRINFOA *result = resolve(address, 1);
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
static bool address_bytes(const SOCKADDR *any, uint8_t bytes[ALR_IO_ADDRESS_BYTES])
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
    ADDRINFOA *result = resolve(address, 1);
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
    int size = sizeof peer;
    return getpeername(io->socket, (struct sockaddr *)&peer, &size) == 0 &&
           address_bytes((const struct sockaddr *)&peer, io->peer) && alr_network_local(io->peer);
}

void alr_io_peer(const struct alr_io *io, uint8_t address[ALR_IO_ADDRESS_BYTES])
{
    assert(io != NULL && address != NULL);
    alr_copy(address, io->peer, ALR_IO_ADDRESS_BYTES);
}

static bool set_option(SOCKET socket, int level, int option)
{
    const BOOL on = TRUE;
    return setsockopt(socket, level, option, (const char *)&on, sizeof on) == 0;
}

/* A new TCP socket. <io> closes it. */
static bool open_socket(struct alr_io *io, int family)
{
    io->socket =
        WSASocketW(family, SOCK_STREAM, IPPROTO_TCP, NULL, 0, WSA_FLAG_OVERLAPPED | WSA_FLAG_NO_HANDLE_INHERIT);
    return io->socket != INVALID_SOCKET && set_option(io->socket, IPPROTO_TCP, TCP_NODELAY) &&
           CreateIoCompletionPort(handle_of(io->socket), completions, 0, 0) != NULL;
}

/* New connections of a listener. */

static struct alr_io *wait_for_socket(const struct backlog *backlog)
{
    struct alr_io *io = stream_new(SOCKET_STREAM);
    if (io == NULL) {
        return NULL;
    }
    if (!open_socket(io, backlog->family)) {
        close_stream(io);
        return NULL;
    }
    io->opening = true;
    io->accepted = true;
    DWORD bytes = 0;
    const BOOL started = AcceptEx(backlog->listener->socket, io->socket, io->in_data, 0, ACCEPT_ADDRESS_BYTES,
                                  ACCEPT_ADDRESS_BYTES, &bytes, &io->in.overlapped);
    begun(&io->in, started != 0, (DWORD)WSAGetLastError());
    return io;
}

static struct alr_io *wait_for_pipe(const struct backlog *backlog, DWORD first)
{
    SECURITY_ATTRIBUTES attributes;
    struct alr_io *io = stream_new(PIPE_STREAM);
    if (io == NULL) {
        return NULL;
    }
    if (!alr_windows_private_pipe(&attributes)) {
        close_stream(io);
        return NULL;
    }
    io->pipe = CreateNamedPipeW(backlog->name, PIPE_ACCESS_DUPLEX | FILE_FLAG_OVERLAPPED | first,
                                PIPE_TYPE_BYTE | PIPE_READMODE_BYTE | PIPE_WAIT | PIPE_REJECT_REMOTE_CLIENTS,
                                PIPE_UNLIMITED_INSTANCES, ALR_IO_BUFFER_BYTES, ALR_IO_BUFFER_BYTES, 0,
                                &attributes);
    (void)LocalFree(attributes.lpSecurityDescriptor); /* It fails only for a wrong pointer. */
    if (io->pipe == INVALID_HANDLE_VALUE || CreateIoCompletionPort(io->pipe, completions, 0, 0) == NULL) {
        close_stream(io);
        return NULL;
    }
    io->accepted = true;
    io->check_user = true;
    io->opening = true;
    const BOOL started = ConnectNamedPipe(io->pipe, &io->in.overlapped);
    const DWORD error = GetLastError();
    if (!started && error == ERROR_PIPE_CONNECTED) {
        io->opening = false; /* The other side was faster, and Windows reports no completion. */
        return io;
    }
    begun(&io->in, started != 0, error);
    return io;
}

static struct alr_io *wait_for_connection(const struct backlog *backlog)
{
    return backlog->listener->kind == SOCKET_LISTENER ? wait_for_socket(backlog) : wait_for_pipe(backlog, 0);
}

static struct backlog *backlog_of(const struct alr_io *listener)
{
    return &backlogs[listener->kind == SOCKET_LISTENER ? 0 : 1];
}

struct alr_io *alr_io_accept(struct alr_io *listener)
{
    assert(listener != NULL && (listener->kind == SOCKET_LISTENER || listener->kind == PIPE_LISTENER));
    struct backlog *backlog = backlog_of(listener);
    struct alr_io *ready = NULL;
    for (size_t i = 0; i < ALR_IO_BACKLOG; i++) {
        struct alr_io *io = backlog->waiting[i];
        if (io != NULL && (io->opening || ready != NULL)) {
            continue;
        }
        if (io != NULL && (io->error != 0 || (io->kind == SOCKET_STREAM && !peer_local(io)))) {
            close_stream(io); /* The other side already left, or it is not in the local network. */
        } else if (io != NULL) {
            ready = io;
        }
        backlog->waiting[i] = wait_for_connection(backlog);
        /* A pipe can be connected already, with no later message from Windows. */
        news = news || (backlog->waiting[i] != NULL && alr_io_connected(backlog->waiting[i]) == ALR_IO_OK);
    }
    return ready;
}

struct alr_io *alr_io_listen_tcp(const char *address, uint16_t port, uint16_t *actual)
{
    ADDRINFOA *info = resolve(address, port);
    struct alr_io *io = info == NULL || backlogs[0].listener != NULL ? NULL : stream_new(SOCKET_LISTENER);
    if (io == NULL) {
        freeaddrinfo(info);
        return NULL;
    }
    /* Without the exclusive option another program can take the port. */
    struct sockaddr_storage bound = {0};
    int size = sizeof bound;
    const bool ready = open_socket(io, info->ai_family) &&
                       set_option(io->socket, SOL_SOCKET, SO_EXCLUSIVEADDRUSE) &&
                       bind(io->socket, info->ai_addr, (int)info->ai_addrlen) == 0 &&
                       listen(io->socket, SOMAXCONN) == 0 &&
                       getsockname(io->socket, (struct sockaddr *)&bound, &size) == 0;
    backlogs[0].family = info->ai_family;
    freeaddrinfo(info);
    if (!ready) {
        close_stream(io);
        return NULL;
    }
    /* The port is at the same place in an IPv4 and an IPv6 address. */
    *actual = ntohs(SS_PORT(&bound));
    backlogs[0].listener = io;
    for (size_t i = 0; i < ALR_IO_BACKLOG; i++) {
        backlogs[0].waiting[i] = wait_for_connection(&backlogs[0]);
    }
    return io;
}

/* A random name, so that no other account can make the pipe first. */
static bool pipe_name(char *name, size_t size)
{
    uint8_t random[NAME_BYTES];
    if (BCryptGenRandom(NULL, random, sizeof random, BCRYPT_USE_SYSTEM_PREFERRED_RNG) != 0) {
        return false;
    }
    int used = snprintf(name, size, "\\\\.\\pipe\\alr-");
    for (size_t i = 0; i < sizeof random && used > 0 && (size_t)used < size; i++) {
        const int part = snprintf(name + used, size - (size_t)used, "%02x", (unsigned int)random[i]);
        used = part == 2 ? used + part : -1;
    }
    return used > 0 && (size_t)used < size;
}

struct alr_io *alr_io_listen_local(const char *folder, char *name, size_t size)
{
    (void)folder; /* A pipe has no place in the file system. */
    struct backlog *backlog = &backlogs[1];
    struct alr_io *io = backlog->listener != NULL ? NULL : stream_new(PIPE_LISTENER);
    if (io == NULL) {
        return NULL;
    }
    if (!pipe_name(name, size) || !alr_windows_wide(name, backlog->name, PIPE_NAME_CHARS)) {
        close_stream(io);
        return NULL;
    }
    backlog->waiting[0] = wait_for_pipe(backlog, FILE_FLAG_FIRST_PIPE_INSTANCE);
    if (backlog->waiting[0] == NULL) {
        close_stream(io);
        return NULL;
    }
    backlog->listener = io;
    for (size_t i = 1; i < ALR_IO_BACKLOG; i++) {
        backlog->waiting[i] = wait_for_connection(backlog);
    }
    return io;
}

/* Pipes for the standard streams of a process. */

/* <flags>: for the end of the other process. */
static struct alr_io *new_pipe(bool to_other, DWORD flags, HANDLE *other)
{
    char name[PIPE_NAME_CHARS];
    wchar_t wide[PIPE_NAME_CHARS];
    SECURITY_ATTRIBUTES attributes;
    SECURITY_ATTRIBUTES inherit = {.nLength = sizeof inherit, .bInheritHandle = TRUE};
    *other = INVALID_HANDLE_VALUE;
    struct alr_io *io = stream_new(PIPE_STREAM);
    if (io == NULL) {
        return NULL;
    }
    if (!pipe_name(name, sizeof name) || !alr_windows_wide(name, wide, PIPE_NAME_CHARS) ||
        !alr_windows_private(&attributes)) {
        close_stream(io);
        return NULL;
    }
    const DWORD direction = to_other ? PIPE_ACCESS_OUTBOUND : PIPE_ACCESS_INBOUND;
    io->pipe = CreateNamedPipeW(wide, direction | FILE_FLAG_OVERLAPPED | FILE_FLAG_FIRST_PIPE_INSTANCE,
                                PIPE_TYPE_BYTE | PIPE_READMODE_BYTE | PIPE_WAIT | PIPE_REJECT_REMOTE_CLIENTS,
                                1, ALR_IO_BUFFER_BYTES, ALR_IO_BUFFER_BYTES, 0, &attributes);
    (void)LocalFree(attributes.lpSecurityDescriptor); /* It fails only for a wrong pointer. */
    if (io->pipe != INVALID_HANDLE_VALUE) {
        /* The same rights as an end of CreatePipe. Some programs read or change the pipe mode. */
        const DWORD rights = to_other ? (DWORD)GENERIC_READ | (DWORD)FILE_WRITE_ATTRIBUTES
                                      : (DWORD)GENERIC_WRITE | (DWORD)FILE_READ_ATTRIBUTES;
        *other = CreateFileW(wide, rights, 0, &inherit, OPEN_EXISTING, flags, NULL);
    }
    if (*other == INVALID_HANDLE_VALUE || CreateIoCompletionPort(io->pipe, completions, 0, 0) == NULL) {
        if (*other != INVALID_HANDLE_VALUE) {
            (void)CloseHandle(*other); /* It was never in use. */
            *other = INVALID_HANDLE_VALUE;
        }
        close_stream(io);
        return NULL;
    }
    return io;
}

struct alr_io *alr_windows_pipe(bool to_other, HANDLE *other)
{
    return new_pipe(to_other, 0, other);
}

struct alr_io *alr_windows_pipe_to_self(bool to_other, HANDLE *other)
{
    return new_pipe(to_other, FILE_FLAG_OVERLAPPED, other);
}

/* Takes an end of alr_windows_pipe_to_self. */
static struct alr_io *take_pipe(DWORD name)
{
    HANDLE pipe = GetStdHandle(name);
    struct alr_io *io = pipe == NULL || GetFileType(pipe) != FILE_TYPE_PIPE ? NULL : stream_new(PIPE_STREAM);
    if (io == NULL) {
        return NULL;
    }
    io->pipe = pipe;
    if (CreateIoCompletionPort(pipe, completions, 0, 0) == NULL) {
        close_stream(io);
        return NULL;
    }
    return io;
}

bool alr_io_open_standard(struct alr_io **in, struct alr_io **out)
{
    *in = take_pipe(STD_INPUT_HANDLE);
    *out = take_pipe(STD_OUTPUT_HANDLE);
    return *in != NULL && *out != NULL;
}

void alr_windows_wake(void)
{
    (void)PostQueuedCompletionStatus(completions, 0, WAKE_KEY, NULL); /* ALR_LOOP_MS limits the wait. */
}

/* Windows cannot wait for each kind of stdin (a file, a console, a simple pipe). So a thread copies it
 * into a pipe. The thread uses only its own data. */
static DWORD WINAPI copy_stdin(void *parameter)
{
    static uint8_t data[ALR_IO_BUFFER_BYTES];
    HANDLE to = parameter;
    HANDLE from = GetStdHandle(STD_INPUT_HANDLE);
    const bool pipe = GetFileType(from) == FILE_TYPE_PIPE;
    DWORD size = 0;
    DWORD written = 0;
    /* A program can write 0 bytes into a pipe. That is not the end. */
    while (ReadFile(from, data, sizeof data, &size, NULL) && (size > 0 || pipe)) {
        if (size > 0 && (!WriteFile(to, data, size, &written, NULL) || written != size)) {
            break;
        }
    }
    (void)CloseHandle(to); /* The other side sees the end. */
    return 0;
}

struct alr_io *alr_io_open_stdin(void)
{
    HANDLE from = GetStdHandle(STD_INPUT_HANDLE);
    HANDLE to = INVALID_HANDLE_VALUE;
    if (from == NULL || from == INVALID_HANDLE_VALUE) {
        return NULL;
    }
    struct alr_io *io = alr_windows_pipe(false, &to);
    if (io == NULL) {
        return NULL;
    }
    HANDLE thread = CreateThread(NULL, 0, copy_stdin, to, 0, NULL);
    if (thread == NULL) {
        (void)CloseHandle(to); /* It was never in use. */
        close_stream(io);
        return NULL;
    }
    (void)CloseHandle(thread); /* The thread continues. It ends with the program at the latest. */
    return io;
}

/* Connections to another program. */

static bool start_connect(struct alr_io *io, const ADDRINFOA *info)
{
    LPFN_CONNECTEX connect_ex = NULL;
    GUID id = WSAID_CONNECTEX;
    DWORD bytes = 0;
    /* ConnectEx needs a socket that has a local address. */
    struct sockaddr_storage any = {.ss_family = (ADDRESS_FAMILY)info->ai_family};
    if (!open_socket(io, info->ai_family) ||
        WSAIoctl(io->socket, SIO_GET_EXTENSION_FUNCTION_POINTER, &id, sizeof id, (void *)&connect_ex,
                 sizeof connect_ex, &bytes, NULL, NULL) != 0 ||
        bind(io->socket, (const struct sockaddr *)&any, (int)info->ai_addrlen) != 0) {
        return false;
    }
    io->opening = true;
    const BOOL started =
        connect_ex(io->socket, info->ai_addr, (int)info->ai_addrlen, NULL, 0, NULL, &io->in.overlapped);
    begun(&io->in, started != 0, (DWORD)WSAGetLastError());
    return true;
}

struct alr_io *alr_io_connect_tcp(const char *address, uint16_t port)
{
    ADDRINFOA *info = resolve(address, port);
    if (info == NULL) {
        return NULL;
    }
    struct alr_io *io = stream_new(SOCKET_STREAM);
    if (io != NULL && !start_connect(io, info)) {
        close_stream(io);
        io = NULL;
    }
    freeaddrinfo(info);
    return io;
}

struct alr_io *alr_io_connect_local(const char *name)
{
    wchar_t wide[PIPE_NAME_CHARS];
    struct alr_io *io = alr_windows_wide(name, wide, PIPE_NAME_CHARS) ? stream_new(PIPE_STREAM) : NULL;
    if (io == NULL) {
        return NULL;
    }
    /* The other side can see which user this is, but it cannot act as this user. */
    io->pipe = CreateFileW(wide, GENERIC_READ | GENERIC_WRITE, 0, NULL, OPEN_EXISTING,
                           FILE_FLAG_OVERLAPPED | SECURITY_SQOS_PRESENT | SECURITY_IDENTIFICATION, NULL);
    /* Each account can see the name of a pipe, and can make a pipe with this name after its program ended. */
    if (io->pipe == INVALID_HANDLE_VALUE || !alr_windows_own_object(io->pipe) ||
        CreateIoCompletionPort(io->pipe, completions, 0, 0) == NULL) {
        close_stream(io);
        return NULL;
    }
    return io;
}

/* The rights of the pipe are the first check. Windows permits this second check only after a read. */
static bool same_user(HANDLE pipe)
{
    if (!ImpersonateNamedPipeClient(pipe)) {
        return false;
    }
    HANDLE token = NULL;
    const bool opened = OpenThreadToken(GetCurrentThread(), TOKEN_QUERY, TRUE, &token) != 0;
    if (!RevertToSelf()) {
        abort(); /* The process must not continue with the rights of the other side. */
    }
    const bool same = opened && alr_windows_same_user(token);
    if (opened) {
        (void)CloseHandle(token); /* The handle was only for reading. */
    }
    return same;
}

enum alr_io_status alr_io_connected(struct alr_io *io)
{
    assert(io != NULL && (io->kind == SOCKET_STREAM || io->kind == PIPE_STREAM));
    if (io->opening) {
        return ALR_IO_WAIT;
    }
    return io->error == 0 ? ALR_IO_OK : ALR_IO_CLOSED;
}

static void start_read(struct alr_io *io)
{
    BOOL started = FALSE;
    DWORD error = 0;
    io->in.overlapped = (OVERLAPPED){0};
    if (io->kind == PIPE_STREAM) {
        started = ReadFile(io->pipe, io->in_data, ALR_IO_BUFFER_BYTES, NULL, &io->in.overlapped);
        error = GetLastError();
    } else {
        WSABUF buffer = {.len = ALR_IO_BUFFER_BYTES, .buf = (char *)io->in_data};
        DWORD flags = 0;
        started = WSARecv(io->socket, &buffer, 1, NULL, &flags, &io->in.overlapped, NULL) == 0;
        error = (DWORD)WSAGetLastError();
    }
    begun(&io->in, started != 0, error);
}

enum alr_io_status alr_io_read(struct alr_io *io, uint8_t *data, size_t size, size_t *done)
{
    assert(io != NULL && data != NULL && size > 0 && done != NULL);
    *done = 0;
    if (io->opening || io->in.busy) {
        return ALR_IO_WAIT;
    }
    const size_t ready = io->in_end - io->in_start;
    if (ready > 0) {
        if (io->check_user && !same_user(io->pipe)) {
            io->error = ERROR_ACCESS_DENIED;
            io->in_end = io->in_start;
            return ALR_IO_CLOSED;
        }
        io->check_user = false;
        *done = ready < size ? ready : size;
        alr_copy(data, io->in_data + io->in_start, *done);
        io->in_start += *done;
        return ALR_IO_OK;
    }
    if (io->ended || io->error != 0) {
        return ALR_IO_CLOSED;
    }
    start_read(io);
    return io->in.busy ? ALR_IO_WAIT : ALR_IO_CLOSED;
}

enum alr_io_status alr_io_write(struct alr_io *io, const uint8_t *data, size_t size, size_t *done)
{
    assert(data != NULL && size > 0 && done != NULL);
    *done = 0;
    const enum alr_io_status status = alr_io_connected(io);
    if (status != ALR_IO_OK || io->out.busy) {
        return status == ALR_IO_OK ? ALR_IO_WAIT : status;
    }
    const DWORD part = size < ALR_IO_BUFFER_BYTES ? (DWORD)size : ALR_IO_BUFFER_BYTES;
    alr_copy(io->out_data, data, part);
    io->out.overlapped = (OVERLAPPED){0};
    BOOL started = FALSE;
    DWORD error = 0;
    if (io->kind == PIPE_STREAM) {
        started = WriteFile(io->pipe, io->out_data, part, NULL, &io->out.overlapped);
        error = GetLastError();
    } else {
        WSABUF buffer = {.len = part, .buf = (char *)io->out_data};
        started = WSASend(io->socket, &buffer, 1, NULL, 0, &io->out.overlapped, NULL) == 0;
        error = (DWORD)WSAGetLastError();
    }
    begun(&io->out, started != 0, error);
    if (!io->out.busy) {
        return ALR_IO_CLOSED;
    }
    *done = part;
    return ALR_IO_OK;
}

enum alr_io_status alr_io_flush(struct alr_io *io)
{
    const enum alr_io_status status = alr_io_connected(io);
    return status == ALR_IO_OK && io->out.busy ? ALR_IO_WAIT : status;
}

void alr_io_end(struct alr_io *io)
{
    assert(io != NULL);
    if (io->kind == SOCKET_STREAM) {
        (void)shutdown(io->socket, SD_SEND); /* It fails only for a connection that is lost. */
    }
}

const char *alr_io_reason(const struct alr_io *io)
{
    assert(io != NULL);
    switch (io->error) {
    case ERROR_CONNECTION_REFUSED:
        return "No program listens on this port.";
    case ERROR_NETWORK_UNREACHABLE:
    case ERROR_HOST_UNREACHABLE:
    case ERROR_SEM_TIMEOUT:
    case WSAENETUNREACH:
    case WSAEHOSTUNREACH:
        return "The address is not reachable.";
    default:
        return "The connection was lost.";
    }
}

void alr_io_close(struct alr_io *io)
{
    assert(io != NULL && io->kind != FREE);
    if (io->kind == SOCKET_LISTENER || io->kind == PIPE_LISTENER) {
        struct backlog *backlog = backlog_of(io);
        for (size_t i = 0; backlog->listener == io && i < ALR_IO_BACKLOG; i++) {
            if (backlog->waiting[i] != NULL) {
                close_stream(backlog->waiting[i]);
                backlog->waiting[i] = NULL;
            }
        }
        backlog->listener = NULL;
    }
    close_stream(io);
}

void alr_io_wait(uint32_t timeout_ms)
{
    DWORD timeout = news ? 0 : timeout_ms;
    news = false;
    /* The limit lets the event loop check its time limits when many transfers complete. */
    for (size_t i = 0; i < stream_count && pump(timeout); i++) {
        timeout = 0;
    }
}
