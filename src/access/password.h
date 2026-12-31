#ifndef ALR_ACCESS_PASSWORD_H
#define ALR_ACCESS_PASSWORD_H

/* The rules for a Tools Password, and the file of the Target that can check it. The file does not have
 * the password. */

#include <stdbool.h>
#include <stdint.h>

#include "access/scram.h"
#include "common/limits.h"
#include "platform/files.h"

struct alr_verifier {
    uint32_t iterations;
    uint8_t salt[ALR_SALT_BYTES];
    uint8_t stored[ALR_SCRAM_KEY_BYTES];
    uint8_t server[ALR_SCRAM_KEY_BYTES];
};

/* Returns NULL if the text can be a Tools Password, or a sentence for the person. */
const char *alr_password_problem(const char *password);

/* Replaces the Tools Password of this Target. */
bool alr_password_save(const char *folder, const char *password);
/* The caller clears <verifier> with alr_tls_clear. */
enum alr_file_status alr_password_load(const char *folder, struct alr_verifier *verifier);

#endif
