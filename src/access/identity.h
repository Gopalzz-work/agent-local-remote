#ifndef ALR_ACCESS_IDENTITY_H
#define ALR_ACCESS_IDENTITY_H

/* The key pair of this PC, and the key IDs that it trusts. They are files in the state folder. */

#include <stdbool.h>
#include <stdint.h>

#include "common/known_targets.h"
#include "tls/tls.h"

/* The two lists. Each line is one key ID as 64 hexadecimal characters. A line that starts with # is a
 * comment. */
#define ALR_TRUSTED_CONTROLLERS "trusted_controllers"
#define ALR_TRUSTED_TARGETS "trusted_targets"

/* Loads the key pair. Makes it if the folder has none. */
bool alr_identity_open(const char *folder, struct alr_tls_identity *identity);

/* A missing file or a file with an error trusts nobody. */
bool alr_trusted(const char *folder, const char *list, const uint8_t id[ALR_TLS_KEY_ID_BYTES]);

/* Adds a key to a list. True if the key is in the list after the call. */
bool alr_trust(const char *folder, const char *list, const uint8_t id[ALR_TLS_KEY_ID_BYTES]);

/* The key ID as 64 hexadecimal characters. */
void alr_key_text(const uint8_t id[ALR_TLS_KEY_ID_BYTES], char text[ALR_KEY_TEXT_BYTES]);

/* Prints the key ID of this PC. Returns the exit code of the program. */
int alr_identity_print(const char *folder);

#endif
