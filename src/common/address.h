#ifndef ALR_COMMON_ADDRESS_H
#define ALR_COMMON_ADDRESS_H

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#include "common/limits.h"

/* The network address of a Target. */
struct alr_address {
    char host[ALR_MAX_ADDRESS_BYTES];
    uint16_t port;
};

/* Reads "192.168.0.5", "192.168.0.5:4000", "fe80::1" or "[fe80::1]:4000". <text> does not need a null
 * character. The host gets its standard form, so that each address has only one text. Call it after
 * alr_io_start. */
bool alr_address_parse(const char *text, size_t size, struct alr_address *address);

/* Writes the address with its port. alr_address_parse can read the text. */
void alr_address_text(const struct alr_address *address, char text[ALR_ADDRESS_TEXT_BYTES]);

#endif
