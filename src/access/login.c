#include "access/login.h"

#include <assert.h>
#include <stdio.h>
#include <string.h>

#include "common/bytes.h"
#include "common/program.h"
#include "tls/tls.h"

/* The header tells the Target that the Controller uses the binding. The name is not important, because a
 * Target has only one password. */
#define HEADER "p=tls-exporter,,"
#define NAME "n=alr,r="
#define PROOF ",p="

enum {
    HEADER_BYTES = sizeof HEADER - 1,
    NAME_BYTES = sizeof NAME - 1,
    PROOF_PREFIX_BYTES = sizeof PROOF - 1,
    NONCE_BYTES = 24,
    NONCE_CHARS = 32,
    KEY_CHARS = 44,
    BINDING_CHARS = 64, /* The header and the binding together have 48 bytes. */
    SALT_CHARS = 88
};

_Static_assert((unsigned int)HEADER_BYTES + ALR_LOGIN_BINDING_BYTES == 48U, "BINDING_CHARS is wrong.");

static bool fits(int length, size_t size)
{
    return length > 0 && (size_t)length < size;
}

static bool make_nonce(char nonce[NONCE_CHARS + 1])
{
    uint8_t random[NONCE_BYTES];
    return alr_random_bytes(random, sizeof random) &&
           alr_base64_write(random, sizeof random, nonce, NONCE_CHARS + 1);
}

/* The characters that the standard permits in a nonce. */
static bool is_nonce(const char *text, size_t length)
{
    for (size_t i = 0; i < length; i++) {
        if (text[i] < '!' || text[i] > '~' || text[i] == ',') {
            return false;
        }
    }
    return true;
}

/* Both sides calculate all of the last message except the proof. */
static bool make_transcript(struct alr_login *login, const char *challenge, const char *nonce,
                            size_t nonce_length)
{
    uint8_t bound[HEADER_BYTES + ALR_LOGIN_BINDING_BYTES];
    char bound_text[BINDING_CHARS + 1];
    alr_copy(bound, HEADER, HEADER_BYTES);
    alr_copy(bound + HEADER_BYTES, login->binding, ALR_LOGIN_BINDING_BYTES);
    if (!alr_base64_write(bound, sizeof bound, bound_text, sizeof bound_text) ||
        !fits(snprintf(login->answer.data, sizeof login->answer.data, "c=%s,r=%.*s", bound_text,
                       (int)nonce_length, nonce),
              sizeof login->answer.data)) {
        return false;
    }
    const int length = snprintf(login->transcript, sizeof login->transcript, "%s,%s,%s", login->first.data,
                                challenge, login->answer.data);
    login->transcript_size = length > 0 ? (size_t)length : 0;
    return fits(length, sizeof login->transcript);
}

bool alr_login_ask(struct alr_login *login, const uint8_t binding[ALR_LOGIN_BINDING_BYTES],
                   struct alr_login_text *out)
{
    assert(login != NULL && binding != NULL && out != NULL);
    char nonce[NONCE_CHARS + 1];
    alr_copy(login->binding, binding, ALR_LOGIN_BINDING_BYTES);
    return make_nonce(nonce) &&
           fits(snprintf(login->first.data, sizeof login->first.data, NAME "%s", nonce),
                sizeof login->first.data) &&
           fits(snprintf(out->data, sizeof out->data, HEADER "%s", login->first.data), sizeof out->data);
}

bool alr_login_challenge(struct alr_login *login, const uint8_t binding[ALR_LOGIN_BINDING_BYTES],
                         const struct alr_verifier *verifier, const struct alr_login_text *in,
                         struct alr_login_text *out)
{
    assert(login != NULL && binding != NULL && verifier != NULL && in != NULL && out != NULL);
    const char *first = in->data + HEADER_BYTES;
    if (strlen(in->data) != (size_t)HEADER_BYTES + NAME_BYTES + NONCE_CHARS ||
        memcmp(in->data, HEADER NAME, (size_t)HEADER_BYTES + NAME_BYTES) != 0 ||
        !is_nonce(first + NAME_BYTES, NONCE_CHARS)) {
        return false;
    }
    char own_nonce[NONCE_CHARS + 1];
    char nonce[(2 * NONCE_CHARS) + 1];
    char salt[SALT_CHARS + 1];
    alr_copy(login->binding, binding, ALR_LOGIN_BINDING_BYTES);
    login->verifier = *verifier;
    return make_nonce(own_nonce) &&
           fits(snprintf(nonce, sizeof nonce, "%s%s", first + NAME_BYTES, own_nonce), sizeof nonce) &&
           alr_base64_write(verifier->salt, sizeof verifier->salt, salt, sizeof salt) &&
           fits(snprintf(login->first.data, sizeof login->first.data, "%s", first),
                sizeof login->first.data) &&
           fits(snprintf(out->data, sizeof out->data, "r=%s,s=%s,i=%u", nonce, salt,
                         (unsigned int)verifier->iterations),
                sizeof out->data) &&
           make_transcript(login, out->data, nonce, strlen(nonce));
}

struct challenge {
    const char *nonce;
    size_t nonce_length;
    uint8_t salt[ALR_MAX_SALT_BYTES];
    size_t salt_size;
    uint32_t iterations;
};

/* The other side can be a false Target, so each part must have a safe value. */
static bool read_challenge(const struct alr_login *login, const char *text, struct challenge *challenge)
{
    const char *own_nonce = login->first.data + NAME_BYTES;
    const char *salt = strstr(text, ",s=");
    const char *iterations = strstr(text, ",i=");
    if (strncmp(text, "r=", 2) != 0 || salt == NULL || iterations == NULL || iterations < salt + 3) {
        return false;
    }
    challenge->nonce = text + 2;
    challenge->nonce_length = (size_t)(salt - challenge->nonce);
    /* A small number of iterations makes each guess fast. A very large one blocks this program. */
    return challenge->nonce_length >= (size_t)2 * NONCE_CHARS &&
           memcmp(challenge->nonce, own_nonce, NONCE_CHARS) == 0 &&
           is_nonce(challenge->nonce, challenge->nonce_length) &&
           alr_base64_read(salt + 3, (size_t)(iterations - (salt + 3)), challenge->salt,
                           sizeof challenge->salt, &challenge->salt_size) &&
           challenge->salt_size >= ALR_SALT_BYTES &&
           alr_parse_number(iterations + 3, ALR_PASSWORD_ITERATIONS, ALR_MAX_PASSWORD_ITERATIONS,
                            &challenge->iterations);
}

bool alr_login_answer(struct alr_login *login, const char *password, const struct alr_login_text *in,
                      struct alr_login_text *out)
{
    assert(login != NULL && password != NULL && in != NULL && out != NULL);
    struct challenge challenge;
    struct alr_scram_keys keys;
    uint8_t proof[ALR_SCRAM_KEY_BYTES];
    char text[KEY_CHARS + 1];
    if (!read_challenge(login, in->data, &challenge) ||
        !make_transcript(login, in->data, challenge.nonce, challenge.nonce_length) ||
        !alr_scram_derive(password, strlen(password), challenge.salt, challenge.salt_size,
                          challenge.iterations, &keys)) {
        return false;
    }
    const bool made = alr_scram_prove(&keys, login->transcript, login->transcript_size, proof) &&
                      alr_base64_write(proof, sizeof proof, text, sizeof text) &&
                      fits(snprintf(out->data, sizeof out->data, "%s" PROOF "%s", login->answer.data, text),
                           sizeof out->data);
    alr_copy(login->server_key, keys.server, sizeof login->server_key);
    alr_tls_clear(&keys, sizeof keys);
    return made;
}

/* Reads the proof. Everything before it must be the text that this side calculated. */
static bool read_proof(const struct alr_login *login, const char *text, uint8_t proof[ALR_SCRAM_KEY_BYTES])
{
    const size_t start = strlen(login->answer.data);
    size_t done = 0;
    return strlen(text) == start + PROOF_PREFIX_BYTES + KEY_CHARS &&
           alr_same_secret(text, login->answer.data, start) &&
           memcmp(text + start, PROOF, PROOF_PREFIX_BYTES) == 0 &&
           alr_base64_read(text + start + PROOF_PREFIX_BYTES, KEY_CHARS, proof, ALR_SCRAM_KEY_BYTES,
                           &done) &&
           done == ALR_SCRAM_KEY_BYTES;
}

bool alr_login_answer_complete(const struct alr_login *login, const struct alr_login_text *in)
{
    uint8_t proof[ALR_SCRAM_KEY_BYTES];
    assert(login != NULL && in != NULL);
    return read_proof(login, in->data, proof);
}

enum alr_login_check alr_login_accept(const struct alr_login *login, const struct alr_login_text *in,
                                      struct alr_login_text *out)
{
    assert(login != NULL && in != NULL && out != NULL);
    uint8_t proof[ALR_SCRAM_KEY_BYTES];
    uint8_t signature[ALR_SCRAM_KEY_BYTES];
    char text[KEY_CHARS + 1];
    if (!read_proof(login, in->data, proof)) {
        return ALR_LOGIN_BAD_MESSAGE;
    }
    if (!alr_scram_check(login->verifier.stored, login->transcript, login->transcript_size, proof)) {
        return ALR_LOGIN_WRONG_PASSWORD;
    }
    return alr_scram_sign(login->verifier.server, login->transcript, login->transcript_size, signature) &&
                   alr_base64_write(signature, sizeof signature, text, sizeof text) &&
                   fits(snprintf(out->data, sizeof out->data, "v=%s", text), sizeof out->data)
               ? ALR_LOGIN_CORRECT
               : ALR_LOGIN_BAD_MESSAGE;
}

bool alr_login_confirm(const struct alr_login *login, const struct alr_login_text *in)
{
    assert(login != NULL && in != NULL);
    uint8_t expected[ALR_SCRAM_KEY_BYTES];
    uint8_t signature[ALR_SCRAM_KEY_BYTES];
    size_t done = 0;
    const bool same =
        alr_scram_sign(login->server_key, login->transcript, login->transcript_size, expected) &&
        strncmp(in->data, "v=", 2) == 0 &&
        alr_base64_read(in->data + 2, strlen(in->data + 2), signature, sizeof signature, &done) &&
        done == sizeof signature && alr_same_secret(signature, expected, sizeof expected);
    alr_tls_clear(expected, sizeof expected);
    return same;
}
