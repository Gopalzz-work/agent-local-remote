/* Takes the place of the holders (target/holder.h), which are other processes. A command here prints one line, reads its
 * input to the end, and ends with code 3. It never becomes a Job, and no Job can start. */

#include <stddef.h>

#include "common/bytes.h"
#include "common/fields.h"
#include "common/operations.h"
#include "common/run.h"
#include "network.h"
#include "packets.h"
#include "platform/process.h"
#include "target/holder.h"

enum { HOLDERS = 128, NOTE_BYTES = 16, RESULT_BYTES = 8, EXIT_CODE = 3 };

/* The packets that the Target Tool sends to one holder. They can come in parts. */
struct holder {
    const struct alr_io *io;
    size_t used; /* Of <start>. */
    size_t skip; /* The rest of the content. */
    uint8_t start[ALR_PACKET_HEADER_BYTES + sizeof(uint16_t)]; /* The header, and the operation of an OPEN. */
};

static struct holder holders[HOLDERS];

static void give_note(struct alr_io *io, uint32_t stream, uint8_t tag)
{
    uint8_t bytes[NOTE_BYTES];
    struct alr_fields note = {.data = bytes, .size = sizeof bytes};
    alr_fields_put_number(&note, tag, 0);
    const uint32_t size = (uint32_t)note.used;
    fuzz_give_packet(io, (struct alr_packet){.type = ALR_PACKET_DATA, .stream = stream, .size = size, .full_size = size},
                     bytes);
}

static void give_result(struct alr_io *io, uint32_t stream, uint32_t status)
{
    uint8_t bytes[RESULT_BYTES];
    alr_put_u32(bytes, status);
    alr_put_u32(bytes + sizeof(uint32_t), EXIT_CODE);
    fuzz_give_packet(io, (struct alr_packet){.type = ALR_PACKET_RESULT, .stream = stream, .size = sizeof bytes,
                                             .full_size = sizeof bytes},
                     bytes);
}

static void answer_open(struct alr_io *io, uint32_t stream, uint16_t operation)
{
    static const uint8_t line[] = "output\n";
    const uint32_t size = sizeof line - 1;
    if (operation != ALR_HOLDER_RUN) {
        give_result(io, stream, ALR_STATUS_FAILED);
        return;
    }
    give_note(io, stream, ALR_HOLDER_POSITION);
    fuzz_give_packet(io, (struct alr_packet){.type = ALR_PACKET_DATA, .channel = ALR_RUN_STDOUT, .stream = stream,
                                             .size = size, .full_size = size},
                     line);
}

static void answer(struct alr_io *io, const struct alr_packet *packet, const uint8_t *content)
{
    if (packet->type == ALR_PACKET_OPEN) {
        answer_open(io, packet->stream, alr_get_u16(content));
    } else if (packet->type == ALR_PACKET_DATA) {
        uint8_t credit[sizeof(uint32_t)];
        alr_put_u32(credit, packet->full_size);
        fuzz_give_packet(io, (struct alr_packet){.type = ALR_PACKET_WINDOW, .stream = packet->stream,
                                                 .size = sizeof credit, .full_size = sizeof credit},
                         credit);
    } else if (packet->type == ALR_PACKET_CANCEL) {
        give_note(io, packet->stream, ALR_HOLDER_NOT_KEPT);
    } else if (packet->type == ALR_PACKET_END) {
        give_result(io, packet->stream, ALR_STATUS_OK);
    }
}

static struct holder *find(const struct alr_io *io)
{
    for (size_t i = 0; i < HOLDERS; i++) {
        if (holders[i].io == io) {
            return &holders[i];
        }
    }
    return NULL;
}

static void read_packets(struct alr_io *io, const uint8_t *data, size_t size)
{
    struct holder *holder = find(io);
    size_t at = 0;
    if (holder == NULL) {
        fuzz_require(false, "This connection has no holder.");
        return;
    }
    while (at < size) {
        if (holder->skip > 0) {
            const size_t part = holder->skip < size - at ? holder->skip : size - at;
            holder->skip -= part;
            at += part;
            continue;
        }
        holder->start[holder->used] = data[at];
        holder->used++;
        at++;
        struct alr_packet packet = {0};
        if (holder->used < ALR_PACKET_HEADER_BYTES) {
            continue;
        }
        fuzz_require(alr_packet_read(holder->start, &packet) == NULL, "The Target Tool sent a wrong packet.");
        const size_t needed = packet.type == ALR_PACKET_OPEN ? sizeof holder->start : ALR_PACKET_HEADER_BYTES;
        if (holder->used == needed) {
            holder->skip = packet.size - (needed - ALR_PACKET_HEADER_BYTES);
            holder->used = 0;
            answer(io, &packet, holder->start + ALR_PACKET_HEADER_BYTES);
        }
    }
}

static struct alr_io *connect_holder(void)
{
    struct alr_io *io = fuzz_connect(FUZZ_PIPE);
    if (io == NULL) {
        return NULL;
    }
    struct holder *holder = find(io); /* Of an old connection in the same place. */
    holder = holder == NULL ? find(NULL) : holder;
    if (holder == NULL) {
        fuzz_require(false, "There are too many holders.");
        return NULL;
    }
    *holder = (struct holder){.io = io};
    io->reads = read_packets;
    fuzz_hello(io);
    return io;
}

/* The report of a new holder: the name of its connection. */
struct alr_io *alr_process_detach(const char *const *arguments)
{
    static const uint8_t name[] = "holder\n";
    struct alr_io *io = fuzz_connect(FUZZ_PIPE);
    (void)arguments;
    if (io != NULL) {
        fuzz_connect_local = connect_holder;
        fuzz_give(io, name, sizeof name - 1);
    }
    return io;
}
