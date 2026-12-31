#ifndef ALR_LINK_COMPRESS_H
#define ALR_LINK_COMPRESS_H

/* LZ4 for the content of one packet. It uses no heap. */

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

/* Remembers for one stream if compression helps. It starts with zeros. After data that does not become
 * much smaller, the next packets are not tried. The number of these packets grows with each such try. */
struct alr_compressor {
    uint32_t skip; /* Packets that are not tried. */
    uint32_t next; /* The value of <skip> after the next try with a bad result. */
};

/* Returns the compressed size. It is always smaller than <size>. 0: send the data with no change. <space> has
 * <size> bytes, and its content can change in each case. */
size_t alr_compress(struct alr_compressor *compressor, const uint8_t *data, size_t size, uint8_t *space);

/* False if the result does not have exactly <full_size> bytes. It never writes more than that. */
bool alr_decompress(const uint8_t *data, size_t size, uint8_t *space, size_t full_size);

#endif
