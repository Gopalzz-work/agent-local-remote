/* The full Broker: the requests of the local connection, and the packets of a hostile Target. Only TLS, the network and
 * the end of the Broker are replaced. A Target with an unknown key must never get a packet. */

#include <stdio.h>

#include "broker/broker.h"
#include "common/bytes.h"
#include "common/known_targets.h"
#include "link/packet.h"
#include "packets.h"
#include "platform/copy.h"
#include "platform/files.h"
#include "platform/platform.h"
#include "tls/tls.h"

enum kind {
    LOCAL_CONNECT, /* With a correct HELLO, if the number is not 255. */
    LOCAL_BYTES,
    LOCAL_PACKET,
    LOCAL_REQUEST, /* Operation (2), number of the Target (1, 4 = the known name), arguments. */
    LOCAL_DATA,
    LOCAL_END,
    LOCAL_CANCEL,
    LOCAL_CLOSE,
    LOCAL_STUCK,
    TARGET_START, /* The first byte (network.h). */
    TARGET_BYTES,
    TARGET_PACKET,
    TARGET_CLOSE,
    TARGET_STUCK,
    TIME, /* In units of 250 ms. */
    KINDS
};

enum { TIME_UNIT_MS = 250, PATH_BYTES = 256, TARGETS = 5, KNOWN_NAME = 4, FIXED_BYTES = 3, NO_HELLO = 255 };

int LLVMFuzzerInitialize(const int *argc, char ***argv);
int LLVMFuzzerTestOneInput(const uint8_t *data, size_t size);

static char state[PATH_BYTES];
static char kit[PATH_BYTES];

/* The linker puts these functions in the place of the real ones (-Wl,--wrap). */
void __wrap_alr_broker_stop(void);
bool __wrap_alr_platform_errors_to_file(const char *path);
bool __wrap_alr_copy_source(const char *name, char *path, size_t size);

/* The Broker cannot start a second time in one process. */
void __wrap_alr_broker_stop(void)
{
}

bool __wrap_alr_platform_errors_to_file(const char *path)
{
    (void)path;
    return true;
}

bool __wrap_alr_copy_source(const char *name, char *path, size_t size)
{
    (void)name; /* It is always "kit". */
    const int length = snprintf(path, size, "%s", kit);
    return length > 0 && (size_t)length < size;
}

static void prepare(const char *root)
{
    char folder[PATH_BYTES];
    static const uint8_t program[5000] = {1};
    fuzz_path(state, sizeof state, root, "state");
    fuzz_path(kit, sizeof kit, root, "kit");
    fuzz_path(folder, sizeof folder, root, "kit/linux-x64");
    fuzz_require(alr_folder_create(folder) && alr_folder_create(state), "The folders cannot be made.");
    fuzz_file(root, "kit/linux-x64/alr-target", program, sizeof program);
    fuzz_file(root, "kit/setup.sh", "exit\n", 5);
}

/* The key 1 has the address 10.0.0.1 and the name "box". So another key at this address is a different PC. */
static void reset_known_targets(const char *root, const char *key)
{
    char text[PATH_BYTES];
    const int length = snprintf(text, sizeof text, "address %.64s 10.0.0.1:1\nname %.64s box\n", key, key);
    fuzz_file(root, "state/" ALR_KNOWN_TARGETS, text, (size_t)length);
}

static void reset(const char *root)
{
    char keys[PATH_BYTES] = "";
    int used = 0;
    for (uint8_t i = 1; i <= 2; i++) {
        uint8_t id[ALR_TLS_KEY_ID_BYTES];
        fuzz_key(i, id);
        for (size_t j = 0; j < sizeof id; j++) {
            used += snprintf(keys + used, sizeof keys - (size_t)used, "%02x", (unsigned int)id[j]);
        }
        used += snprintf(keys + used, sizeof keys - (size_t)used, "\n");
        fuzz_key_has_access[i] = true;
    }
    fuzz_file(root, "state/trusted_targets", keys, (size_t)used);
    reset_known_targets(root, keys);
}

static void check(const char *root)
{
    (void)root;
}

static void request(struct alr_io *io, const uint8_t *data, size_t size)
{
    static uint8_t content[ALR_BLOCK_BYTES];
    char target[ALR_MAX_ADDRESS_BYTES];
    if (size < FIXED_BYTES) {
        return;
    }
    const unsigned int number = data[2] % TARGETS;
    const int length = number == KNOWN_NAME ? snprintf(target, sizeof target, "box")
                                            : snprintf(target, sizeof target, "10.0.0.%u:1", number);
    const size_t used = FIXED_BYTES + (size_t)length;
    const size_t left = size - FIXED_BYTES;
    const size_t part = left < sizeof content - used ? left : sizeof content - used;
    alr_copy(content, data, 2);
    content[2] = (uint8_t)length;
    alr_copy(content + FIXED_BYTES, target, (size_t)length);
    alr_copy(content + used, data + FIXED_BYTES, part);
    fuzz_request(io, content, used + part);
}

static void local_command(uint8_t kind, struct alr_io *io, const struct fuzz_command *command)
{
    if (kind == LOCAL_BYTES) {
        fuzz_give(io, command->data, command->size);
    } else if (kind == LOCAL_PACKET) {
        fuzz_packet(io, command->data, command->size);
    } else if (kind == LOCAL_REQUEST) {
        request(io, command->data, command->size);
    } else if (kind == LOCAL_DATA) {
        fuzz_data(io, command->data, command->size);
    } else if (kind == LOCAL_END || kind == LOCAL_CANCEL) {
        fuzz_empty(io, kind == LOCAL_END ? ALR_PACKET_END : ALR_PACKET_CANCEL);
    } else if (kind == LOCAL_CLOSE) {
        io->ended = true;
    } else {
        io->stuck = !io->stuck;
    }
}

static void target_command(uint8_t kind, struct alr_io *io, const struct fuzz_command *command)
{
    if (kind == TARGET_START) {
        fuzz_start(io, command->data, command->size);
    } else if (kind == TARGET_BYTES) {
        fuzz_give(io, command->data, command->size);
    } else if (kind == TARGET_PACKET) {
        fuzz_packet(io, command->data, command->size);
    } else if (kind == TARGET_CLOSE) {
        io->ended = true;
    } else {
        io->stuck = !io->stuck;
    }
}

static void run_command(const struct fuzz_command *command)
{
    const uint8_t kind = command->kind % KINDS;
    const bool local = kind < TARGET_START;
    struct alr_io *io = fuzz_connection(local ? FUZZ_INCOMING : FUZZ_OUTGOING, command->number);
    if (kind == TIME) {
        fuzz_time_passes((uint64_t)command->number * TIME_UNIT_MS);
    } else if (kind == LOCAL_CONNECT) {
        io = fuzz_connect(FUZZ_INCOMING);
        if (io != NULL && command->number != NO_HELLO) {
            fuzz_hello(io);
        }
    } else if (io != NULL && local) {
        local_command(kind, io, command);
    } else if (io != NULL) {
        target_command(kind, io, command);
    }
}

static void run(const char *root)
{
    (void)root;
    (void)alr_broker_run(state, UINT32_MAX); /* Longer than all inputs together. */
    fuzz_require(false, "The Broker ended.");
}

int LLVMFuzzerInitialize(const int *argc, char ***argv)
{
    static const struct fuzz_program program = {
        .prepare = prepare, .reset = reset, .command = run_command, .check = check, .run = run};
    (void)argc;
    (void)argv;
    fuzz_open(&program);
    return 0;
}

int LLVMFuzzerTestOneInput(const uint8_t *data, size_t size)
{
    fuzz_run(data, size);
    return 0;
}
