#include "packets.h"

#include "common/bytes.h"

enum { FIXED_BYTES = 6 };

void fuzz_give_packet(struct alr_io *io, struct alr_packet packet, const uint8_t *content)
{
    uint8_t header[ALR_PACKET_HEADER_BYTES];
    alr_packet_write(&packet, header);
    fuzz_give(io, header, sizeof header);
    fuzz_give(io, content, packet.size);
}

static size_t limited(size_t size)
{
    return size < ALR_BLOCK_BYTES ? size : ALR_BLOCK_BYTES;
}

void fuzz_hello(struct alr_io *io)
{
    /* "Access", "can read LZ4", and the version. */
    static const uint8_t content[] = {1, 1, 0, 0, '0', '.', '1', '.', '0'};
    fuzz_give_packet(io, (struct alr_packet){.type = ALR_PACKET_HELLO, .size = sizeof content, .full_size = sizeof content},
                     content);
}

void fuzz_start(struct alr_io *io, const uint8_t *data, size_t size)
{
    const uint8_t first = size > 0 ? data[0] : 1;
    if (io->started) {
        return;
    }
    io->started = true;
    fuzz_give(io, &first, 1);
    if ((first & FUZZ_HELLO) != 0) {
        fuzz_hello(io);
    }
}

void fuzz_packet(struct alr_io *io, const uint8_t *data, size_t size)
{
    if (size < FIXED_BYTES) {
        return;
    }
    const size_t length = limited(size - FIXED_BYTES);
    const struct alr_packet packet = {.type = data[0],
                                      .flags = data[1],
                                      .channel = data[2],
                                      .stream = data[3],
                                      .size = (uint32_t)length,
                                      .full_size = data[1] == 0 ? (uint32_t)length : alr_get_u16(data + 4)};
    fuzz_give_packet(io, packet, data + FIXED_BYTES);
}

void fuzz_request(struct alr_io *io, const uint8_t *content, size_t size)
{
    const uint32_t length = (uint32_t)limited(size);
    io->stream++;
    fuzz_give_packet(io, (struct alr_packet){.type = ALR_PACKET_OPEN, .stream = io->stream, .size = length,
                                             .full_size = length},
                     content);
}

void fuzz_data(struct alr_io *io, const uint8_t *data, size_t size)
{
    if (size < 2) {
        return;
    }
    const uint32_t length = (uint32_t)limited(size - 1);
    fuzz_give_packet(io, (struct alr_packet){.type = ALR_PACKET_DATA, .channel = data[0], .stream = io->stream,
                                             .size = length, .full_size = length},
                     data + 1);
}

void fuzz_empty(struct alr_io *io, uint8_t type)
{
    fuzz_give_packet(io, (struct alr_packet){.type = type, .stream = io->stream}, NULL);
}
