#include "target/version.h"

#include <assert.h>
#include <stdio.h>

bool alr_version_start(struct alr_version *version)
{
    version->hash = EVP_MD_CTX_new();
    return version->hash != NULL && EVP_DigestInit_ex(version->hash, EVP_sha256(), NULL) == 1;
}

bool alr_version_add(struct alr_version *version, const uint8_t *data, size_t size)
{
    assert(version->hash != NULL);
    return EVP_DigestUpdate(version->hash, data, size) == 1;
}

bool alr_version_text(struct alr_version *version, char text[ALR_FILE_VERSION_CHARS + 1])
{
    uint8_t bytes[EVP_MAX_MD_SIZE];
    unsigned int size = 0;
    assert(version->hash != NULL);
    text[0] = '\0';
    if (EVP_DigestFinal_ex(version->hash, bytes, &size) != 1 || size < ALR_FILE_VERSION_CHARS / 2) {
        return false;
    }
    for (size_t i = 0; i < ALR_FILE_VERSION_CHARS / 2; i++) {
        if (snprintf(text + 2 * i, 3, "%02x", (unsigned)bytes[i]) != 2) {
            return false;
        }
    }
    return true;
}

void alr_version_stop(struct alr_version *version)
{
    EVP_MD_CTX_free(version->hash);
    version->hash = NULL;
}
