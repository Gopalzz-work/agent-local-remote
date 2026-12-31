#ifndef ALR_COMMON_BYTES_H
#define ALR_COMMON_BYTES_H

#include <stddef.h>
#include <stdint.h>
#include <string.h>

/* These functions return their first argument, which is never an error. So they hide the result in one
 * place. <size> can be 0. The caller checks that the bytes fit. */
static inline void alr_copy(void *to, const void *from, size_t size)
{
    if (size > 0) {
        (void)memcpy(to, from, size);
    }
}

/* The two places can overlap. */
static inline void alr_move(void *to, const void *from, size_t size)
{
    if (size > 0) {
        (void)memmove(to, from, size);
    }
}

/* Numbers in packets. The highest byte is first. */

static inline void alr_put_u16(uint8_t *bytes, uint16_t value)
{
    const uint32_t wide = value;
    bytes[0] = (uint8_t)(wide >> 8U);
    bytes[1] = (uint8_t)(wide & 0xFFU);
}

static inline uint32_t alr_get_byte(const uint8_t *bytes, size_t index)
{
    return bytes[index];
}

static inline uint16_t alr_get_u16(const uint8_t *bytes)
{
    return (uint16_t)((alr_get_byte(bytes, 0) << 8U) | alr_get_byte(bytes, 1));
}

static inline void alr_put_u32(uint8_t *bytes, uint32_t value)
{
    bytes[0] = (uint8_t)(value >> 24U);
    bytes[1] = (uint8_t)((value >> 16U) & 0xFFU);
    bytes[2] = (uint8_t)((value >> 8U) & 0xFFU);
    bytes[3] = (uint8_t)(value & 0xFFU);
}

static inline uint32_t alr_get_u32(const uint8_t *bytes)
{
    return (alr_get_byte(bytes, 0) << 24U) | (alr_get_byte(bytes, 1) << 16U) |
           (alr_get_byte(bytes, 2) << 8U) | alr_get_byte(bytes, 3);
}

static inline void alr_put_u64(uint8_t *bytes, uint64_t value)
{
    alr_put_u32(bytes, (uint32_t)(value >> 32U));
    alr_put_u32(bytes + 4, (uint32_t)(value & UINT32_MAX));
}

static inline uint64_t alr_get_u64(const uint8_t *bytes)
{
    return ((uint64_t)alr_get_u32(bytes) << 32U) | alr_get_u32(bytes + 4);
}

#endif
