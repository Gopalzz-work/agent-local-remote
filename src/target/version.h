#ifndef ALR_TARGET_VERSION_H
#define ALR_TARGET_VERSION_H

/* The version of a file: the start of the SHA-256 hash of its content. A read gives it, and an edit must
 * give it back. The Target Tool keeps no list of the files that were read. */

#include <openssl/evp.h>
#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#include "common/limits.h"

struct alr_version {
    EVP_MD_CTX *hash; /* NULL: not started. */
};

bool alr_version_start(struct alr_version *version);
bool alr_version_add(struct alr_version *version, const uint8_t *data, size_t size);
/* Writes lower case characters and a null character. */
bool alr_version_text(struct alr_version *version, char text[ALR_FILE_VERSION_CHARS + 1]);
/* A version that did not start is correct too. */
void alr_version_stop(struct alr_version *version);

#endif
