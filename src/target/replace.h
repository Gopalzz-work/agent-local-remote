#ifndef ALR_TARGET_REPLACE_H
#define ALR_TARGET_REPLACE_H

/* Replaces exact text in the content of a file. The rules:
 *   - A line end in the old text finds LF and CR LF. The new text gets the line ends of the place where
 *     it goes, so that the file keeps its line ends.
 *   - The old and the new text are UTF-8. In a UTF-16 file they become UTF-16.
 *   - All other bytes stay the same. */

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#include "target/text.h"

enum alr_replace_status {
    ALR_REPLACE_MORE, /* Call alr_replace_step again. */
    ALR_REPLACE_DONE,
    ALR_REPLACE_SAME,     /* The old and the new text are equal. */
    ALR_REPLACE_ENCODING, /* The text does not fit the encoding of the file. */
    ALR_REPLACE_LARGE     /* The result does not fit. */
};

/* The memory comes from the caller. <symbols> and <next> have ALR_MAX_EDIT_TEXT_BYTES entries. A symbol
 * is a byte, a UTF-16 unit or a line end. */
struct alr_replace {
    const uint8_t *file;
    size_t file_size;
    uint8_t *output;
    size_t output_space;
    size_t output_size;
    uint16_t *symbols; /* The old text, then the new text. */
    uint32_t *next;
    size_t old_count;
    size_t new_count;
    enum alr_encoding encoding;
    size_t unit;     /* The bytes of one symbol. */
    size_t position; /* The next symbol of the file. */
    size_t copied;   /* The part of the file that is in the output or was replaced. */
    size_t matched;  /* The symbols of the old text that fit at this position. */
    uint32_t count;
    bool all;
    bool windows_lines; /* The last line end was CR LF. */
};

/* Set the members file, file_size, output, output_space, symbols, next and all before the call. */
enum alr_replace_status alr_replace_start(struct alr_replace *replace, const uint8_t *old_text, size_t old_size,
                                          const uint8_t *new_text, size_t new_size);
/* Does a small part of the work. After DONE, <count> is the number of places where the old text is. The
 * output is complete if <all> is true or <count> is 1. */
enum alr_replace_status alr_replace_step(struct alr_replace *replace);

#endif
