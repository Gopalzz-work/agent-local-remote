#include "cli/json.h"

#include <inttypes.h>
#include <stdbool.h>

static bool in_range(uint8_t byte, uint32_t low, uint32_t high)
{
    return byte >= low && byte <= high;
}

/* The size of the correct UTF-8 character at the start of <data>, or 0. See RFC 3629, section 4. */
static size_t character_size(const uint8_t *data, size_t size)
{
    const uint32_t first = data[0];
    if (first < 0x80U) {
        return 1;
    }
    size_t length = 0;
    if (first >= 0xC2U && first <= 0xDFU) {
        length = 2;
    } else if (first >= 0xE0U && first <= 0xEFU) {
        length = 3;
    } else if (first >= 0xF0U && first <= 0xF4U) {
        length = 4;
    }
    if (length == 0 || length > size) {
        return 0;
    }
    /* The second byte has a smaller range for long forms, surrogates and numbers above U+10FFFF. */
    const uint32_t low = first == 0xE0U ? 0xA0U : (first == 0xF0U ? 0x90U : 0x80U);
    const uint32_t high = first == 0xEDU ? 0x9FU : (first == 0xF4U ? 0x8FU : 0xBFU);
    if (!in_range(data[1], low, high)) {
        return 0;
    }
    for (size_t i = 2; i < length; i++) {
        if (!in_range(data[i], 0x80U, 0xBFU)) {
            return 0;
        }
    }
    return length;
}

void alr_json_text(FILE *file, const uint8_t *data, size_t size)
{
    size_t at = 0;
    while (at < size) {
        const size_t length = character_size(data + at, size - at);
        const uint32_t byte = data[at];
        /* The caller finds each write error with ferror. */
        if (length == 0) {
            (void)fputs("\\ufffd", file);
        } else if (byte == '\n') {
            (void)fputs("\\n", file);
        } else if (byte == '"' || byte == '\\') {
            (void)fprintf(file, "\\%c", (int)byte);
        } else if (byte < 0x20U || byte == 0x7FU) {
            (void)fprintf(file, "\\u%04" PRIx32, byte);
        } else {
            (void)fwrite(data + at, 1, length, file);
        }
        at += length == 0 ? 1 : length;
    }
}
