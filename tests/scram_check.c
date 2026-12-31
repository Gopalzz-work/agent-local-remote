/* scram_check <case>     exit code 0: the result is correct
 *   standard_example   the example of RFC 7677, section 3
 *   same_connection    a login works when both sides have the same TLS connection
 *   other_connection   the Target refuses an answer that was made for another TLS connection */

#include <stdbool.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "access/login.h"
#include "access/scram.h"

#define PASSWORD "pencil"
#define SALT "W22ZaJ0SNY7soEsUEjb6gQ=="
#define ITERATIONS 4096U
#define MESSAGE                                                                                       \
    "n=user,r=rOprNGfwEbeRWgbNEkqO,r=rOprNGfwEbeRWgbNEkqO%hvYDpWUa2RaTCAfuxFIlj)hNlF$k0,"             \
    "s=" SALT ",i=4096,c=biws,r=rOprNGfwEbeRWgbNEkqO%hvYDpWUa2RaTCAfuxFIlj)hNlF$k0"
#define PROOF "dHzbZapWIk4jUhN+Ute9ytag9zjfMHgsqmmiz7AndVQ="
#define SIGNATURE "6rriTRBi23WpRR/wtup+mMhUZUn/dB5nLTJRsjl95G4="

static bool matches(const char *what, const uint8_t bytes[ALR_SCRAM_KEY_BYTES], const char *expected)
{
    char text[64];
    if (alr_base64_write(bytes, ALR_SCRAM_KEY_BYTES, text, sizeof text) && strcmp(text, expected) == 0) {
        return true;
    }
    (void)fprintf(stderr, "The %s is wrong.\n", what); /* The exit code reports the error. */
    return false;
}

static bool check_example(void)
{
    uint8_t salt[32];
    uint8_t proof[ALR_SCRAM_KEY_BYTES];
    uint8_t signature[ALR_SCRAM_KEY_BYTES];
    size_t salt_size = 0;
    struct alr_scram_keys keys;
    if (!alr_base64_read(SALT, strlen(SALT), salt, sizeof salt, &salt_size) ||
        !alr_scram_derive(PASSWORD, strlen(PASSWORD), salt, salt_size, ITERATIONS, &keys) ||
        !alr_scram_prove(&keys, MESSAGE, strlen(MESSAGE), proof) ||
        !alr_scram_sign(keys.server, MESSAGE, strlen(MESSAGE), signature)) {
        return false;
    }
    if (!matches("proof", proof, PROOF) || !matches("signature", signature, SIGNATURE) ||
        !alr_scram_check(keys.stored, MESSAGE, strlen(MESSAGE), proof)) {
        return false;
    }
    proof[0] = (uint8_t)(proof[0] ^ 1U);
    return !alr_scram_check(keys.stored, MESSAGE, strlen(MESSAGE), proof);
}

/* A false Target between the two sides has one TLS connection to each of them. It can only pass the
 * messages on. */
static bool check_binding(bool same)
{
    static const char password[] = "correct horse battery";
    const uint8_t first[ALR_LOGIN_BINDING_BYTES] = {1};
    const uint8_t second[ALR_LOGIN_BINDING_BYTES] = {2};
    struct alr_verifier verifier = {.iterations = ALR_PASSWORD_ITERATIONS, .salt = {3}};
    struct alr_scram_keys keys;
    struct alr_login controller;
    struct alr_login target;
    struct alr_login_text in;
    struct alr_login_text out;
    if (!alr_scram_derive(password, strlen(password), verifier.salt, sizeof verifier.salt,
                          verifier.iterations, &keys)) {
        return false;
    }
    for (size_t i = 0; i < ALR_SCRAM_KEY_BYTES; i++) {
        verifier.stored[i] = keys.stored[i];
        verifier.server[i] = keys.server[i];
    }
    if (!alr_login_ask(&controller, first, &in) ||
        !alr_login_challenge(&target, same ? first : second, &verifier, &in, &out) ||
        !alr_login_answer(&controller, password, &out, &in)) {
        return false;
    }
    const enum alr_login_check check = alr_login_accept(&target, &in, &out);
    return same ? check == ALR_LOGIN_CORRECT && alr_login_confirm(&controller, &out)
                : check == ALR_LOGIN_BAD_MESSAGE;
}

int main(int argc, char *argv[])
{
    bool correct = false;
    if (argc == 2 && strcmp(argv[1], "standard_example") == 0) {
        correct = check_example();
    } else if (argc == 2 && strcmp(argv[1], "same_connection") == 0) {
        correct = check_binding(true);
    } else if (argc == 2 && strcmp(argv[1], "other_connection") == 0) {
        correct = check_binding(false);
    }
    return correct ? EXIT_SUCCESS : EXIT_FAILURE;
}
