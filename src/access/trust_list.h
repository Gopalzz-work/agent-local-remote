#ifndef ALR_ACCESS_TRUST_LIST_H
#define ALR_ACCESS_TRUST_LIST_H

/* Reads a list of access/identity.h as a whole, and removes a key from it. */

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#include "common/limits.h"
#include "tls/tls.h"

struct alr_key_id {
    uint8_t bytes[ALR_TLS_KEY_ID_BYTES];
};

/* Reads each key one time, in the order of the file. Returns false if the file cannot be read. A missing
 * file is an empty list. */
bool alr_trust_list(const char *folder, const char *list, struct alr_key_id keys[ALR_MAX_TRUSTED_KEYS],
                    size_t *count);

/* Removes a key. True if the key is not in the list after the call. The other lines do not change. */
bool alr_untrust(const char *folder, const char *list, const uint8_t id[ALR_TLS_KEY_ID_BYTES]);

/* Reads 64 hexadecimal characters. They have the form of the list: digits and small letters. */
bool alr_key_id_read(const char *text, size_t size, struct alr_key_id *key);

#endif
