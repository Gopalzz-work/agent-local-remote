#ifndef ALR_LINK_PACKET_H
#define ALR_LINK_PACKET_H

/* The header of a packet. It has ALR_PACKET_HEADER_BYTES bytes:
 *   0  version    1  type    2  flags    3  channel
 *   4  stream     8  size of the content in this packet
 *   12 size of the content after decompression */

#include <stdbool.h>
#include <stdint.h>

#define ALR_PACKET_HEADER_BYTES 16U
#define ALR_PACKET_VERSION 1U
/* The content is compressed with LZ4. Only DATA packets can have this flag. */
#define ALR_PACKET_LZ4 0x01U

enum alr_packet_type {
    ALR_PACKET_HELLO = 1,
    ALR_PACKET_OPEN = 2,
    ALR_PACKET_DATA = 3,
    ALR_PACKET_END = 4,
    ALR_PACKET_WINDOW = 5,
    ALR_PACKET_RESULT = 6,
    ALR_PACKET_CANCEL = 7,
    ALR_PACKET_PING = 8,
    ALR_PACKET_PONG = 9
};

struct alr_packet {
    uint8_t type;
    uint8_t flags;
    uint8_t channel;
    uint32_t stream;
    uint32_t size;
    uint32_t full_size;
};

void alr_packet_write(const struct alr_packet *packet, uint8_t bytes[ALR_PACKET_HEADER_BYTES]);

/* Checks each field, so that the caller can use the sizes. Returns NULL, or a text that explains the
 * error. */
const char *alr_packet_read(const uint8_t bytes[ALR_PACKET_HEADER_BYTES], struct alr_packet *packet);

#endif
