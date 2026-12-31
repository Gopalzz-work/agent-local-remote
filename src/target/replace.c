#include "target/replace.h"

#include <assert.h>
#include <string.h>

#include "common/bytes.h"
#include "common/limits.h"

enum { STEP_SYMBOLS = 262144 };

/* One symbol of the file and its size in bytes. CR LF is one symbol. */
static uint16_t symbol_at(const struct alr_replace *replace, size_t position, size_t *size)
{
    const uint8_t *data = replace->file + position;
    const size_t unit = replace->unit;
    const uint32_t first = unit == 1 ? data[0] : alr_text_unit(replace->encoding, data);
    *size = unit;
    if (first == '\r' && replace->file_size - position >= 2 * unit) {
        const uint32_t second = unit == 1 ? data[1] : alr_text_unit(replace->encoding, data + unit);
        if (second == '\n') {
            *size = 2 * unit;
            return '\n';
        }
    }
    return (uint16_t)first;
}

/* Changes UTF-8 or bytes to symbols. There are never more symbols than bytes. */
static bool to_symbols(const struct alr_replace *replace, const uint8_t *text, size_t size, uint16_t *symbols,
                       size_t *count)
{
    size_t position = 0;
    *count = 0;
    while (position < size) {
        uint32_t code = text[position];
        size_t used = 1;
        if (replace->unit > 1) {
            used = alr_utf8_read(text + position, size - position, &code);
            if (used == 0) {
                return false;
            }
        }
        if (code == '\r' && size - position >= 2 && text[position + 1] == '\n') {
            code = '\n';
            used = 2;
        }
        position += used;
        if (code > UINT16_MAX) {
            symbols[*count] = (uint16_t)(0xD800U + ((code - 0x10000U) >> 10U));
            symbols[*count + 1] = (uint16_t)(0xDC00U + ((code - 0x10000U) & 0x3FFU));
            *count += 2;
        } else {
            symbols[*count] = (uint16_t)code;
            *count += 1;
        }
    }
    return true;
}

/* For each start of the old text: the length of its longest end that is also a start of the old text.
 * So a search never goes back in the file (Knuth, Morris and Pratt). */
static void prepare_search(struct alr_replace *replace)
{
    const uint16_t *old = replace->symbols;
    size_t matched = 0;
    replace->next[0] = 0;
    for (size_t i = 1; i < replace->old_count; i++) {
        while (matched > 0 && old[i] != old[matched]) {
            matched = replace->next[matched - 1];
        }
        matched += old[i] == old[matched] ? 1 : 0;
        replace->next[i] = (uint32_t)matched;
    }
}

static bool has_only_ascii(const uint8_t *text, size_t size)
{
    for (size_t i = 0; i < size; i++) {
        if (text[i] >= 0x80U) {
            return false;
        }
    }
    return true;
}

static bool is_utf8(const uint8_t *text, size_t size)
{
    uint32_t code = 0;
    size_t position = 0;
    while (position < size) {
        const size_t used = alr_utf8_read(text + position, size - position, &code);
        if (used == 0) {
            return false;
        }
        position += used;
    }
    return true;
}

/* Text with other characters than ASCII must not bring a second encoding into a file. */
static bool fits_encoding(const struct alr_replace *replace, const uint8_t *text, size_t size)
{
    return replace->unit > 1 || has_only_ascii(text, size) ||
           is_utf8(text, size) == is_utf8(replace->file, replace->file_size);
}

/* The line ends before the first one of the file do not exist, so its kind is the kind of the file. */
static bool first_line_is_windows(const struct alr_replace *replace)
{
    size_t size = 0;
    for (size_t i = replace->position; replace->file_size - i >= replace->unit; i += size) {
        if (symbol_at(replace, i, &size) == '\n') {
            return size > replace->unit;
        }
    }
    return false;
}

enum alr_replace_status alr_replace_start(struct alr_replace *replace, const uint8_t *old_text, size_t old_size,
                                          const uint8_t *new_text, size_t new_size)
{
    assert(old_size > 0 && old_size + new_size <= ALR_MAX_EDIT_TEXT_BYTES);
    size_t mark = 0;
    replace->encoding = alr_text_encoding(replace->file, replace->file_size, &mark);
    replace->unit = replace->encoding == ALR_ENCODING_BYTES ? 1 : 2;
    replace->position = mark;
    replace->copied = 0;
    replace->matched = 0;
    replace->count = 0;
    replace->output_size = 0;
    if (!fits_encoding(replace, old_text, old_size) || !fits_encoding(replace, new_text, new_size) ||
        !to_symbols(replace, old_text, old_size, replace->symbols, &replace->old_count) ||
        !to_symbols(replace, new_text, new_size, replace->symbols + replace->old_count, &replace->new_count)) {
        return ALR_REPLACE_ENCODING;
    }
    if (replace->old_count == replace->new_count &&
        memcmp(replace->symbols, replace->symbols + replace->old_count,
               replace->old_count * sizeof *replace->symbols) == 0) {
        return ALR_REPLACE_SAME;
    }
    prepare_search(replace);
    replace->windows_lines = first_line_is_windows(replace);
    return ALR_REPLACE_MORE;
}

static bool copy_file(struct alr_replace *replace, size_t end)
{
    const size_t size = end - replace->copied;
    if (size > replace->output_space - replace->output_size) {
        return false;
    }
    alr_copy(replace->output + replace->output_size, replace->file + replace->copied, size);
    replace->output_size += size;
    replace->copied = end;
    return true;
}

static bool put_symbol(struct alr_replace *replace, uint16_t symbol)
{
    if (replace->unit > replace->output_space - replace->output_size) {
        return false;
    }
    uint8_t *output = replace->output + replace->output_size;
    const uint32_t wide = symbol;
    if (replace->unit == 1) {
        output[0] = (uint8_t)wide;
    } else {
        const bool little = replace->encoding == ALR_ENCODING_UTF16_LE;
        output[little ? 0 : 1] = (uint8_t)(wide & 0xFFU);
        output[little ? 1 : 0] = (uint8_t)(wide >> 8U);
    }
    replace->output_size += replace->unit;
    return true;
}

/* Finds the start of the old text that ends at <end>, and the kind of its first line end. */
static size_t find_start(const struct alr_replace *replace, size_t end, bool *windows_lines)
{
    size_t start = end;
    for (size_t i = replace->old_count; i > 0; i--) {
        start -= replace->unit;
        if (replace->symbols[i - 1] == '\n') {
            size_t size = 0;
            /* The CR before this LF belongs to the same symbol. */
            *windows_lines = start >= replace->unit &&
                             symbol_at(replace, start - replace->unit, &size) == '\n' && size > replace->unit;
            start -= *windows_lines ? replace->unit : 0;
        }
    }
    return start;
}

static bool put_new_text(struct alr_replace *replace, size_t end)
{
    bool windows_lines = replace->windows_lines;
    const size_t start = find_start(replace, end, &windows_lines);
    if (!copy_file(replace, start)) {
        return false;
    }
    const uint16_t *text = replace->symbols + replace->old_count;
    for (size_t i = 0; i < replace->new_count; i++) {
        if ((text[i] == '\n' && windows_lines && !put_symbol(replace, '\r')) || !put_symbol(replace, text[i])) {
            return false;
        }
    }
    replace->copied = end;
    return true;
}

enum alr_replace_status alr_replace_step(struct alr_replace *replace)
{
    const uint16_t *old = replace->symbols;
    for (int i = 0; i < STEP_SYMBOLS; i++) {
        size_t size = 0;
        if (replace->file_size - replace->position < replace->unit) {
            const bool needed = replace->all || replace->count == 1;
            return needed && !copy_file(replace, replace->file_size) ? ALR_REPLACE_LARGE : ALR_REPLACE_DONE;
        }
        const uint16_t symbol = symbol_at(replace, replace->position, &size);
        replace->position += size;
        while (replace->matched > 0 && old[replace->matched] != symbol) {
            replace->matched = replace->next[replace->matched - 1];
        }
        replace->matched += old[replace->matched] == symbol ? 1 : 0;
        if (replace->matched == replace->old_count) {
            replace->count++;
            if ((replace->all || replace->count == 1) && !put_new_text(replace, replace->position)) {
                return ALR_REPLACE_LARGE;
            }
            /* Places that overlap are different places, but only one of them can be replaced. */
            replace->matched = replace->all ? 0 : replace->next[replace->matched - 1];
        }
        if (symbol == '\n') {
            replace->windows_lines = size > replace->unit;
        }
    }
    return ALR_REPLACE_MORE;
}
