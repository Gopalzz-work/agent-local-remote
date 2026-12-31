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
 * character. The caller checks the host with alr_io_address_valid. */
bool alr_address_parse(const char *text, size_t size, struct alr_address *address);

#endif
