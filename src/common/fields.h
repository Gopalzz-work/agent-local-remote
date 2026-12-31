#ifndef ALR_COMMON_FIELDS_H
#define ALR_COMMON_FIELDS_H

/* A list of fields: the tag (1 byte), the size of the value (2 bytes), the value. Files and packets use
 * it. A reader ignores a tag that it does not know, so that a newer version can add fields. (Only the
 * options of a command are different: see common/run.h.) */

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

struct alr_fields {
    uint8_t *data;
    size_t size;
    size_t used;
    bool full; /* A field did not fit, and it is not in the list. */
};

struct alr_field {
    uint8_t tag;
    size_t size;
    const uint8_t *value;
};

void alr_fields_put(struct alr_fields *fields, uint8_t tag, const void *value, size_t size);
void alr_fields_put_number(struct alr_fields *fields, uint8_t tag, uint64_t value);
void alr_fields_put_text(struct alr_fields *fields, uint8_t tag, const char *text);

/* Reads the field at <at> and moves <at>. False at the end, and for data that is not correct. */
bool alr_fields_next(const uint8_t *data, size_t size, size_t *at, struct alr_field *field);
/* 0 if the size is wrong. */
uint64_t alr_field_number(const struct alr_field *field);
/* Cuts a text that is too long. The result ends with a null character. */
void alr_field_text(const struct alr_field *field, char *text, size_t size);

#endif
