#ifndef ALR_FUZZ_PACKETS_H
#define ALR_FUZZ_PACKETS_H

/* Packets with a correct header from the data of a command, so that the fuzzer does not need to find the sizes. */

#include <stddef.h>
#include <stdint.h>

#include "link/packet.h"
#include "network.h"
#include "world.h"

/* A packet with <packet.size> bytes of content. */
void fuzz_give_packet(struct alr_io *io, struct alr_packet packet, const uint8_t *content);
/* The first byte of a connection (see network.h), and the correct HELLO if it asks for it. */
void fuzz_start(struct alr_io *io, const uint8_t *data, size_t size);
/* The correct HELLO. */
void fuzz_hello(struct alr_io *io);
/* Data: type (1), flags (1), channel (1), stream (1), size after decompression (2), content. */
void fuzz_packet(struct alr_io *io, const uint8_t *data, size_t size);
/* OPEN with the next stream number. */
void fuzz_request(struct alr_io *io, const uint8_t *content, size_t size);
/* DATA for the last stream. Data: channel (1), content. */
void fuzz_data(struct alr_io *io, const uint8_t *data, size_t size);
/* END or CANCEL for the last stream. */
void fuzz_empty(struct alr_io *io, uint8_t type);

#endif
