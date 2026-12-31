#include "link/compress.h"

#include <assert.h>
#include <lz4.h>

#include "common/limits.h"

/* A result must save this part of the size (1/8). If not, the data does not compress well. */
enum { GOOD_PART = 8 };

_Static_assert(ALR_BLOCK_BYTES <= LZ4_MAX_INPUT_SIZE, "The sizes must fit in an int.");

size_t alr_compress(struct alr_compressor *compressor, const uint8_t *data, size_t size, uint8_t *space)
{
    assert(compressor != NULL && data != NULL && space != NULL && size <= ALR_BLOCK_BYTES);
    if (size < ALR_MIN_COMPRESS_BYTES) {
        return 0;
    }
    if (compressor->skip > 0) {
        compressor->skip--;
        return 0;
    }
    /* LZ4 stops with 0 if the result needs more than this space, so a result is always smaller. */
    const int result = LZ4_compress_default((const char *)data, (char *)space, (int)size, (int)size - 1);
    const size_t packed = result > 0 ? (size_t)result : 0;
    if (packed > 0 && size - packed >= size / GOOD_PART) {
        compressor->next = 0;
        return packed;
    }
    const uint32_t longer = compressor->next == 0 ? 1U : compressor->next * 2U;
    compressor->next = longer < ALR_MAX_COMPRESS_SKIP ? longer : ALR_MAX_COMPRESS_SKIP;
    compressor->skip = compressor->next;
    return packed;
}

bool alr_decompress(const uint8_t *data, size_t size, uint8_t *space, size_t full_size)
{
    assert(data != NULL && space != NULL && size <= ALR_BLOCK_BYTES && full_size <= ALR_BLOCK_BYTES);
    const int result = LZ4_decompress_safe((const char *)data, (char *)space, (int)size, (int)full_size);
    return result >= 0 && (size_t)result == full_size;
}
