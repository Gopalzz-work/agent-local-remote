#ifndef ALR_COMMON_SAFE_TEXT_H
#define ALR_COMMON_SAFE_TEXT_H

/* Texts of another PC cannot control the terminal of this one. Each line that alr itself writes with an error text, a
 * name or a value of a Target goes through this module. The output of a command and the content of a file do not,
 * because they must arrive with no change.
 *
 * It replaces the control characters: 0x00 to 0x1F, 0x7F, and U+0080 to U+009F, also as one byte that is not UTF-8.
 * Each other byte stays. */

#include <stddef.h>
#include <stdint.h>

enum alr_safe_kind {
    /* A name in a list. Each control character becomes "?". */
    ALR_SAFE_NAME,
    /* A sentence or a command. A line end and a tab become a space, so that it stays on its line. */
    ALR_SAFE_SENTENCE,
    /* A finished table. Its line ends and tabs stay. */
    ALR_SAFE_TABLE
};

/* The size of the correct UTF-8 character at the start of <data>, or 0. <size> is 1 or more. */
size_t alr_character_size(const uint8_t *data, size_t size);

/* Changes <data> in place. Returns its new size, which is never larger. */
size_t alr_safe_bytes(uint8_t *data, size_t size, enum alr_safe_kind kind);
void alr_safe_text(char *text, enum alr_safe_kind kind);

/* The number of bytes at the end that can be the start of a longer character: 0 to 3. A caller that gets a text in
 * parts keeps them for the next part. */
size_t alr_unfinished_bytes(const uint8_t *data, size_t size);

#endif
