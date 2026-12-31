#include "access/scram.h"

#include <assert.h>
#include <limits.h>
#include <openssl/crypto.h>
#include <openssl/evp.h>
#include <openssl/hmac.h>
#include <openssl/rand.h>
#include <openssl/sha.h>
#include <string.h>

#include "common/bytes.h"
#include "tls/tls.h"

/* The largest value that this module changes from or to base64, and the size of its text. */
enum { BASE64_BYTES = 96, BASE64_CHARS = 128, GROUP_BYTES = 3, GROUP_CHARS = 4 };

_Static_assert(ALR_SCRAM_KEY_BYTES == SHA256_DIGEST_LENGTH, "SCRAM-SHA-256 has keys of this size.");

static bool hmac(const uint8_t key[ALR_SCRAM_KEY_BYTES], const char *message, size_t size,
                 uint8_t result[ALR_SCRAM_KEY_BYTES])
{
    unsigned int length = 0;
    return HMAC(EVP_sha256(), key, (int)ALR_SCRAM_KEY_BYTES, (const unsigned char *)message, size, result,
                &length) != NULL &&
           length == ALR_SCRAM_KEY_BYTES;
}

bool alr_scram_derive(const char *password, size_t password_size, const uint8_t *salt, size_t salt_size,
                      uint32_t iterations, struct alr_scram_keys *keys)
{
    assert(password != NULL && salt != NULL && keys != NULL);
    assert(password_size <= INT_MAX && salt_size <= INT_MAX && iterations > 0 && iterations <= INT_MAX);
    uint8_t salted[ALR_SCRAM_KEY_BYTES];
    const bool derived =
        PKCS5_PBKDF2_HMAC(password, (int)password_size, salt, (int)salt_size, (int)iterations, EVP_sha256(),
                          (int)sizeof salted, salted) == 1 &&
        hmac(salted, "Client Key", strlen("Client Key"), keys->client) &&
        hmac(salted, "Server Key", strlen("Server Key"), keys->server) &&
        SHA256(keys->client, sizeof keys->client, keys->stored) != NULL;
    alr_tls_clear(salted, sizeof salted);
    if (!derived) {
        alr_tls_clear(keys, sizeof *keys);
    }
    return derived;
}

static void combine(uint8_t result[ALR_SCRAM_KEY_BYTES], const uint8_t other[ALR_SCRAM_KEY_BYTES])
{
    for (size_t i = 0; i < ALR_SCRAM_KEY_BYTES; i++) {
        const uint32_t byte = (uint32_t)result[i] ^ (uint32_t)other[i];
        result[i] = (uint8_t)byte;
    }
}

bool alr_scram_prove(const struct alr_scram_keys *keys, const char *message, size_t size,
                     uint8_t proof[ALR_SCRAM_KEY_BYTES])
{
    assert(keys != NULL && message != NULL && proof != NULL);
    if (!hmac(keys->stored, message, size, proof)) {
        return false;
    }
    combine(proof, keys->client);
    return true;
}

bool alr_scram_check(const uint8_t stored[ALR_SCRAM_KEY_BYTES], const char *message, size_t size,
                     const uint8_t proof[ALR_SCRAM_KEY_BYTES])
{
    assert(stored != NULL && message != NULL && proof != NULL);
    uint8_t key[ALR_SCRAM_KEY_BYTES];
    uint8_t hash[ALR_SCRAM_KEY_BYTES];
    bool correct = hmac(stored, message, size, key);
    if (correct) {
        combine(key, proof);
        correct = SHA256(key, sizeof key, hash) != NULL && alr_same_secret(hash, stored, sizeof hash);
    }
    alr_tls_clear(key, sizeof key);
    alr_tls_clear(hash, sizeof hash);
    return correct;
}

bool alr_scram_sign(const uint8_t server[ALR_SCRAM_KEY_BYTES], const char *message, size_t size,
                    uint8_t signature[ALR_SCRAM_KEY_BYTES])
{
    assert(server != NULL && message != NULL && signature != NULL);
    return hmac(server, message, size, signature);
}

bool alr_same_secret(const void *first, const void *second, size_t size)
{
    return CRYPTO_memcmp(first, second, size) == 0;
}

bool alr_random_bytes(uint8_t *bytes, size_t size)
{
    assert(bytes != NULL && size <= INT_MAX);
    return RAND_bytes(bytes, (int)size) == 1;
}

bool alr_base64_write(const uint8_t *bytes, size_t size, char *text, size_t text_size)
{
    assert(bytes != NULL && text != NULL && size <= BASE64_BYTES);
    const size_t length = (size + GROUP_BYTES - 1) / GROUP_BYTES * GROUP_CHARS;
    return length < text_size &&
           EVP_EncodeBlock((unsigned char *)text, bytes, (int)size) == (int)length;
}

bool alr_base64_read(const char *text, size_t length, uint8_t *bytes, size_t size, size_t *done)
{
    assert(text != NULL && bytes != NULL && done != NULL);
    uint8_t block[BASE64_BYTES];
    char again[BASE64_CHARS + 1];
    *done = 0;
    if (length == 0 || length > BASE64_CHARS || length % GROUP_CHARS != 0 ||
        EVP_DecodeBlock(block, (const unsigned char *)text, (int)length) < 0) {
        return false;
    }
    size_t used = length / GROUP_CHARS * GROUP_BYTES;
    used -= text[length - 1] == '=' ? 1U : 0U;
    used -= text[length - 2] == '=' ? 1U : 0U;
    /* OpenSSL also accepts other forms of the same bytes. */
    const bool same = used <= size && alr_base64_write(block, used, again, sizeof again) &&
                      strlen(again) == length && alr_same_secret(again, text, length);
    if (same) {
        alr_copy(bytes, block, used);
        *done = used;
    }
    alr_tls_clear(block, sizeof block);
    alr_tls_clear(again, sizeof again);
    return same;
}
