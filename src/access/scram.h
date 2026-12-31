#ifndef ALR_ACCESS_SCRAM_H
#define ALR_ACCESS_SCRAM_H

/* The calculations of SCRAM-SHA-256 (RFC 5802 and RFC 7677), and the base64 text that it uses. */

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#define ALR_SCRAM_KEY_BYTES 32U

/* What a side calculates from the password. Clear it after use with alr_tls_clear. */
struct alr_scram_keys {
    uint8_t client[ALR_SCRAM_KEY_BYTES];
    uint8_t stored[ALR_SCRAM_KEY_BYTES];
    uint8_t server[ALR_SCRAM_KEY_BYTES];
};

/* This function is slow by design. */
bool alr_scram_derive(const char *password, size_t password_size, const uint8_t *salt, size_t salt_size,
                      uint32_t iterations, struct alr_scram_keys *keys);

/* <message> is the AuthMessage of the standard. */
bool alr_scram_prove(const struct alr_scram_keys *keys, const char *message, size_t size,
                     uint8_t proof[ALR_SCRAM_KEY_BYTES]);
/* True if the side that made <proof> has the client key. */
bool alr_scram_check(const uint8_t stored[ALR_SCRAM_KEY_BYTES], const char *message, size_t size,
                     const uint8_t proof[ALR_SCRAM_KEY_BYTES]);
bool alr_scram_sign(const uint8_t server[ALR_SCRAM_KEY_BYTES], const char *message, size_t size,
                    uint8_t signature[ALR_SCRAM_KEY_BYTES]);

/* The time does not depend on the content. */
bool alr_same_secret(const void *first, const void *second, size_t size);
bool alr_random_bytes(uint8_t *bytes, size_t size);

/* Writes a text with a null character. Returns false if it does not fit. */
bool alr_base64_write(const uint8_t *bytes, size_t size, char *text, size_t text_size);
/* Accepts only the text that alr_base64_write makes. <done> gets the number of bytes. */
bool alr_base64_read(const char *text, size_t length, uint8_t *bytes, size_t size, size_t *done);

#endif
