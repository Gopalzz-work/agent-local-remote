#ifndef ALR_COMMON_BYTES_H
#define ALR_COMMON_BYTES_H

/* Numbers in packets. The highest byte is first. */

#include <stdint.h>

static inline void alr_put_u16(uint8_t *bytes, uint16_t value)
{
    bytes[0] = (uint8_t)(value >> 8);
    bytes[1] = (uint8_t)(value & 0xFFU);
}

static inline uint16_t alr_get_u16(const uint8_t *bytes)
{
    return (uint16_t)(((uint32_t)bytes[0] << 8) | bytes[1]);
}

static inline void alr_put_u32(uint8_t *bytes, uint32_t value)
{
    alr_put_u16(bytes, (uint16_t)(value >> 16));
    alr_put_u16(bytes + 2, (uint16_t)(value & 0xFFFFU));
}

static inline uint32_t alr_get_u32(const uint8_t *bytes)
{
    return ((uint32_t)alr_get_u16(bytes) << 16) | alr_get_u16(bytes + 2);
}

#endif
