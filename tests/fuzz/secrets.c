#include "secrets.h"

#include <string.h>

#include "common/bytes.h"
#include "world.h"

static struct alr_scram_keys keys;
static uint8_t next_random;

/* The linker puts these functions in the place of the real ones (-Wl,--wrap). */
bool __real_alr_scram_derive(const char *password, size_t password_size, const uint8_t *salt, size_t salt_size,
                             uint32_t iterations, struct alr_scram_keys *result);
bool __wrap_alr_scram_derive(const char *password, size_t password_size, const uint8_t *salt, size_t salt_size,
                             uint32_t iterations, struct alr_scram_keys *result);
bool __wrap_alr_random_bytes(uint8_t *bytes, size_t size);

bool __wrap_alr_scram_derive(const char *password, size_t password_size, const uint8_t *salt, size_t salt_size,
                             uint32_t iterations, struct alr_scram_keys *result)
{
    (void)password;
    (void)password_size;
    (void)salt;
    fuzz_require(salt_size >= ALR_SALT_BYTES && salt_size <= ALR_MAX_SALT_BYTES && iterations >= ALR_PASSWORD_ITERATIONS &&
                     iterations <= ALR_MAX_PASSWORD_ITERATIONS,
                 "The login uses numbers that are not safe.");
    *result = keys;
    return true;
}

bool __wrap_alr_random_bytes(uint8_t *bytes, size_t size)
{
    for (size_t i = 0; i < size; i++) {
        bytes[i] = next_random;
        next_random = (uint8_t)(next_random + 1U);
    }
    return true;
}

void fuzz_reset_random(void)
{
    next_random = 0;
}

void fuzz_make_keys(struct alr_verifier *verifier)
{
    verifier->iterations = ALR_PASSWORD_ITERATIONS;
    (void)memset(verifier->salt, 's', sizeof verifier->salt); /* It returns its first argument. */
    fuzz_require(__real_alr_scram_derive(FUZZ_PASSWORD, strlen(FUZZ_PASSWORD), verifier->salt, sizeof verifier->salt,
                                         verifier->iterations, &keys),
                 "The keys of the password cannot be calculated.");
    alr_copy(verifier->stored, keys.stored, sizeof verifier->stored);
    alr_copy(verifier->server, keys.server, sizeof verifier->server);
}
