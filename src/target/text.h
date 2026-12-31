#ifndef ALR_TARGET_TEXT_H
#define ALR_TARGET_TEXT_H

/* The text in a file. Agents send and receive UTF-8. A file can also have UTF-16 with a byte order mark,
 * which some Windows programs write. Each other encoding stays as it is. */

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

enum alr_encoding { ALR_ENCODING_BYTES, ALR_ENCODING_UTF16_LE, ALR_ENCODING_UTF16_BE };

/* <mark> is the size of the byte order mark. */
enum alr_encoding alr_text_encoding(const uint8_t *data, size_t size, size_t *mark);

/* One unit of a UTF-16 text. */
uint32_t alr_text_unit(enum alr_encoding encoding, const uint8_t *data);

/* Reads one character. Returns its size, or 0 if it is not correct UTF-8. */
size_t alr_utf8_read(const uint8_t *data, size_t size, uint32_t *code);

/* Changes the parts of a file to UTF-8, from the start to the end. It starts with zeros. */
struct alr_decoder {
    bool started;
    enum alr_encoding encoding;
    size_t waiting; /* The bytes of a character that is not complete. */
    uint8_t part[4];
};

/* The largest output for <size> bytes of input. */
#define ALR_DECODED_BYTES(size) (((size) + 4U) / 2U * 3U + 3U)

/* The first call needs at least 3 bytes, if the file has them. It removes the byte order mark. <last>
 * tells that no more data follows. Returns the size of the output. */
size_t alr_text_decode(struct alr_decoder *decoder, const uint8_t *data, size_t size, bool last, uint8_t *output);

#endif
