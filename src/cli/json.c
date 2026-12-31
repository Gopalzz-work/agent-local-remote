#include "cli/json.h"

#include <inttypes.h>

#include "common/safe_text.h"

void alr_json_text(FILE *file, const uint8_t *data, size_t size)
{
    size_t at = 0;
    while (at < size) {
        const size_t length = alr_character_size(data + at, size - at);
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
        } else if (byte == 0xC2U && data[at + 1] < 0xA0U) {
            /* U+0080 to U+009F. Some terminals obey them. */
            (void)fprintf(file, "\\u%04" PRIx32, (uint32_t)data[at + 1]);
        } else {
            (void)fwrite(data + at, 1, length, file);
        }
        at += length == 0 ? 1 : length;
    }
}
