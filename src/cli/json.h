#ifndef ALR_CLI_JSON_H
#define ALR_CLI_JSON_H

#include <stddef.h>
#include <stdint.h>
#include <stdio.h>

/* Writes the text inside a JSON string, without the quotes. Bytes that are not UTF-8 become U+FFFD.
 * The caller checks the file for errors at the end. */
void alr_json_text(FILE *file, const uint8_t *data, size_t size);

#endif
