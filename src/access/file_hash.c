#include "access/file_hash.h"

#include <openssl/evp.h>
#include <stddef.h>

#include "common/limits.h"
#include "platform/disk.h"

static bool add_file(EVP_MD_CTX *context, struct alr_disk_file *file, uint64_t *size)
{
    static uint8_t data[ALR_BLOCK_BYTES];
    size_t done = 0;
    *size = 0;
    do {
        if (alr_disk_read(file, data, sizeof data, &done) != ALR_DISK_OK ||
            EVP_DigestUpdate(context, data, done) != 1) {
            return false;
        }
        *size += done;
    } while (done > 0 && *size <= ALR_MAX_PROGRAM_BYTES);
    return done == 0;
}

bool alr_file_hash(const char *path, uint8_t hash[ALR_FILE_HASH_BYTES], uint64_t *size)
{
    struct alr_disk_file file;
    _Static_assert(ALR_FILE_HASH_BYTES == 256 / 8, "SHA-256 has 32 bytes.");
    if (alr_disk_open(path, &file) != ALR_DISK_OK) {
        return false;
    }
    EVP_MD_CTX *context = EVP_MD_CTX_new();
    const bool good = context != NULL && EVP_DigestInit_ex(context, EVP_sha256(), NULL) == 1 &&
                      add_file(context, &file, size) && EVP_DigestFinal_ex(context, hash, NULL) == 1;
    EVP_MD_CTX_free(context);
    alr_disk_close(&file);
    return good;
}
