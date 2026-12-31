#include "common/safe_text.h"

#include <assert.h>
#include <stdbool.h>
#include <string.h>

#include "common/bytes.h"

enum { LONGEST_CHARACTER = 4 };

static bool in_range(uint8_t byte, uint32_t low, uint32_t high)
{
    return byte >= low && byte <= high;
}

/* See RFC 3629, section 4. */
size_t alr_character_size(const uint8_t *data, size_t size)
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

/* A byte from 0x80 to 0x9F at the start of a character is not UTF-8. A terminal with an old encoding obeys it. */
static bool is_control(const uint8_t *data, size_t length)
{
    const uint32_t first = data[0];
    return first < 0x20U || (first >= 0x7FU && first < 0xA0U) || (first == 0xC2U && length == 2 && data[1] < 0xA0U);
}

static uint8_t replacement(uint8_t byte, enum alr_safe_kind kind)
{
    if (kind == ALR_SAFE_TABLE && (byte == '\n' || byte == '\t')) {
        return byte;
    }
    return kind == ALR_SAFE_SENTENCE && (byte == '\n' || byte == '\r' || byte == '\t') ? ' ' : '?';
}

size_t alr_safe_bytes(uint8_t *data, size_t size, enum alr_safe_kind kind)
{
    assert(data != NULL || size == 0);
    size_t used = 0;
    size_t at = 0;
    while (at < size) {
        const size_t length = alr_character_size(data + at, size - at);
        const size_t taken = length == 0 ? 1 : length;
        if (is_control(data + at, length)) {
            data[used] = replacement(data[at], kind);
            used++;
        } else {
            alr_move(data + used, data + at, taken);
            used += taken;
        }
        at += taken;
    }
    return used;
}

void alr_safe_text(char *text, enum alr_safe_kind kind)
{
    assert(text != NULL);
    text[alr_safe_bytes((uint8_t *)text, strlen(text), kind)] = '\0';
}

size_t alr_unfinished_bytes(const uint8_t *data, size_t size)
{
    assert(data != NULL || size == 0);
    for (size_t count = 1; count < LONGEST_CHARACTER && count <= size; count++) {
        const uint32_t byte = data[size - count];
        if (byte >= 0xC0U) {
            const size_t length = byte < 0xE0U ? 2 : (byte < 0xF0U ? 3 : LONGEST_CHARACTER);
            return length > count ? count : 0;
        }
        if (byte < 0x80U) {
            return 0;
        }
    }
    return 0;
}
