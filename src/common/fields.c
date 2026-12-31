#include "common/fields.h"

#include <assert.h>
#include <string.h>

#include "common/bytes.h"

enum { HEADER_BYTES = 3, NUMBER_BYTES = 8 };

void alr_fields_put(struct alr_fields *fields, uint8_t tag, const void *value, size_t size)
{
    assert(fields != NULL && fields->used <= fields->size);
    const size_t space = fields->size - fields->used;
    if (size > UINT16_MAX || space < HEADER_BYTES || size > space - HEADER_BYTES) {
        fields->full = true;
        return;
    }
    uint8_t *at = fields->data + fields->used;
    at[0] = tag;
    alr_put_u16(at + 1, (uint16_t)size);
    alr_copy(at + HEADER_BYTES, value, size);
    fields->used += HEADER_BYTES + size;
}

void alr_fields_put_number(struct alr_fields *fields, uint8_t tag, uint64_t value)
{
    uint8_t bytes[NUMBER_BYTES];
    alr_put_u64(bytes, value);
    alr_fields_put(fields, tag, bytes, sizeof bytes);
}

void alr_fields_put_text(struct alr_fields *fields, uint8_t tag, const char *text)
{
    alr_fields_put(fields, tag, text, strlen(text));
}

bool alr_fields_next(const uint8_t *data, size_t size, size_t *at, struct alr_field *field)
{
    assert(*at <= size);
    if (size - *at < HEADER_BYTES) {
        return false;
    }
    const size_t length = alr_get_u16(data + *at + 1);
    if (length > size - *at - HEADER_BYTES) {
        return false;
    }
    *field = (struct alr_field){.tag = data[*at], .size = length, .value = data + *at + HEADER_BYTES};
    *at += HEADER_BYTES + length;
    return true;
}

uint64_t alr_field_number(const struct alr_field *field)
{
    return field->size == NUMBER_BYTES ? alr_get_u64(field->value) : 0;
}

void alr_field_text(const struct alr_field *field, char *text, size_t size)
{
    assert(size > 0);
    const size_t length = field->size < size ? field->size : size - 1;
    alr_copy(text, field->value, length);
    text[length] = '\0';
}
