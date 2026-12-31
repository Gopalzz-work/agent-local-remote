#include "link/packet.h"

#include <assert.h>
#include <stddef.h>

#include "common/bytes.h"
#include "common/limits.h"

struct rule {
    uint32_t minimum;
    uint32_t maximum;
    bool has_stream;
};

/* The permitted sizes of each type. A type with a maximum of 0 and no stream is PING or PONG. */
static const struct rule rules[] = {
    [ALR_PACKET_HELLO] = {4, 4 + ALR_MAX_VERSION_BYTES, false},
    [ALR_PACKET_OPEN] = {2, ALR_BLOCK_BYTES, true},
    [ALR_PACKET_DATA] = {1, ALR_BLOCK_BYTES, true},
    [ALR_PACKET_END] = {0, 0, true},
    [ALR_PACKET_WINDOW] = {4, 4, true},
    [ALR_PACKET_RESULT] = {8, 8 + ALR_MAX_RESULT_TEXT_BYTES, true},
    [ALR_PACKET_CANCEL] = {0, 0, true},
    [ALR_PACKET_PING] = {0, 0, false},
    [ALR_PACKET_PONG] = {0, 0, false},
};

void alr_packet_write(const struct alr_packet *packet, uint8_t bytes[ALR_PACKET_HEADER_BYTES])
{
    assert(packet != NULL);
    assert(packet->size <= ALR_BLOCK_BYTES);
    bytes[0] = ALR_PACKET_VERSION;
    bytes[1] = packet->type;
    bytes[2] = packet->flags;
    bytes[3] = packet->channel;
    alr_put_u32(bytes + 4, packet->stream);
    alr_put_u32(bytes + 8, packet->size);
    alr_put_u32(bytes + 12, packet->full_size);
}

const char *alr_packet_read(const uint8_t bytes[ALR_PACKET_HEADER_BYTES], struct alr_packet *packet)
{
    assert(packet != NULL);
    *packet = (struct alr_packet){.type = bytes[1],
                                  .flags = bytes[2],
                                  .channel = bytes[3],
                                  .stream = alr_get_u32(bytes + 4),
                                  .size = alr_get_u32(bytes + 8),
                                  .full_size = alr_get_u32(bytes + 12)};
    if (bytes[0] != ALR_PACKET_VERSION) {
        return "The other side uses a different packet version.";
    }
    if (packet->type < ALR_PACKET_HELLO || packet->type > ALR_PACKET_PONG) {
        return "A packet has an unknown type.";
    }
    const struct rule *rule = &rules[packet->type];
    if (packet->full_size < rule->minimum || packet->full_size > rule->maximum) {
        return "A packet has a wrong size.";
    }
    if (rule->has_stream != (packet->stream != 0)) {
        return "A packet has a wrong stream number.";
    }
    if (packet->channel != 0 && packet->type != ALR_PACKET_DATA) {
        return "A packet has a wrong channel.";
    }
    if (packet->flags == 0) {
        return packet->size == packet->full_size ? NULL : "A packet has two different sizes.";
    }
    if (packet->flags != ALR_PACKET_LZ4 || packet->type != ALR_PACKET_DATA) {
        return "A packet has a wrong flag.";
    }
    return packet->size > 0 && packet->size < packet->full_size ? NULL
                                                               : "A compressed packet has a wrong size.";
}
