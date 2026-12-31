#include "target/text.h"

#include "common/bytes.h"

enum { REPLACEMENT = 0xFFFD, HIGH_FIRST = 0xD800, LOW_FIRST = 0xDC00, LOW_LAST = 0xDFFF, PAIR_FIRST = 0x10000 };

enum alr_encoding alr_text_encoding(const uint8_t *data, size_t size, size_t *mark)
{
    *mark = 0;
    if (size >= 3 && data[0] == 0xEF && data[1] == 0xBB && data[2] == 0xBF) {
        *mark = 3;
        return ALR_ENCODING_BYTES;
    }
    if (size >= 2 && data[0] == 0xFF && data[1] == 0xFE) {
        *mark = 2;
        return ALR_ENCODING_UTF16_LE;
    }
    if (size >= 2 && data[0] == 0xFE && data[1] == 0xFF) {
        *mark = 2;
        return ALR_ENCODING_UTF16_BE;
    }
    return ALR_ENCODING_BYTES;
}

static uint32_t unit_at(enum alr_encoding encoding, const uint8_t *data)
{
    const uint32_t first = alr_get_byte(data, 0);
    const uint32_t second = alr_get_byte(data, 1);
    return encoding == ALR_ENCODING_UTF16_LE ? (second << 8U) | first : (first << 8U) | second;
}

static size_t put_utf8(uint32_t code, uint8_t *output)
{
    if (code < 0x80U) {
        output[0] = (uint8_t)code;
        return 1;
    }
    if (code < 0x800U) {
        output[0] = (uint8_t)(0xC0U | (code >> 6U));
        output[1] = (uint8_t)(0x80U | (code & 0x3FU));
        return 2;
    }
    if (code < PAIR_FIRST) {
        output[0] = (uint8_t)(0xE0U | (code >> 12U));
        output[1] = (uint8_t)(0x80U | ((code >> 6U) & 0x3FU));
        output[2] = (uint8_t)(0x80U | (code & 0x3FU));
        return 3;
    }
    output[0] = (uint8_t)(0xF0U | (code >> 18U));
    output[1] = (uint8_t)(0x80U | ((code >> 12U) & 0x3FU));
    output[2] = (uint8_t)(0x80U | ((code >> 6U) & 0x3FU));
    output[3] = (uint8_t)(0x80U | (code & 0x3FU));
    return 4;
}

/* Changes the waiting bytes, if they are a complete character. */
static size_t decode_waiting(struct alr_decoder *decoder, bool last, uint8_t *output)
{
    if (decoder->waiting < 2) {
        return 0;
    }
    const uint32_t unit = unit_at(decoder->encoding, decoder->part);
    if (unit < HIGH_FIRST || unit > LOW_LAST) {
        decoder->waiting = 0;
        return put_utf8(unit, output);
    }
    if (unit < LOW_FIRST && decoder->waiting < sizeof decoder->part && !last) {
        return 0;
    }
    if (unit < LOW_FIRST && decoder->waiting == sizeof decoder->part) {
        const uint32_t low = unit_at(decoder->encoding, decoder->part + 2);
        if (low >= LOW_FIRST && low <= LOW_LAST) {
            decoder->waiting = 0;
            return put_utf8(PAIR_FIRST + ((unit - HIGH_FIRST) << 10U) + (low - LOW_FIRST), output);
        }
    }
    /* Half of a pair. The bytes after it are a new character. */
    decoder->waiting -= 2;
    alr_move(decoder->part, decoder->part + 2, decoder->waiting);
    return put_utf8(REPLACEMENT, output);
}

size_t alr_text_decode(struct alr_decoder *decoder, const uint8_t *data, size_t size, bool last, uint8_t *output)
{
    size_t position = 0;
    size_t used = 0;
    if (!decoder->started) {
        decoder->started = true;
        decoder->encoding = alr_text_encoding(data, size, &position);
    }
    if (decoder->encoding == ALR_ENCODING_BYTES) {
        alr_copy(output, data + position, size - position);
        return size - position;
    }
    while (position < size) {
        decoder->part[decoder->waiting] = data[position];
        decoder->waiting++;
        position++;
        if (decoder->waiting % 2 == 0) {
            used += decode_waiting(decoder, false, output + used);
            /* Half of a pair can leave one complete character. */
            used += decoder->waiting == 2 ? decode_waiting(decoder, false, output + used) : 0;
        }
    }
    if (last) {
        used += decode_waiting(decoder, true, output + used);
        used += decoder->waiting > 0 ? put_utf8(REPLACEMENT, output + used) : 0;
        decoder->waiting = 0;
    }
    return used;
}
