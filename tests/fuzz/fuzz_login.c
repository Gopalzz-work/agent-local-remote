/* The texts of a login, on both sides. The first byte selects the message. A wrong text must never be correct. */

#include <stdio.h>
#include <string.h>

#include "access/login.h"
#include "common/bytes.h"
#include "secrets.h"
#include "world.h"

/* CHANGED: the correct text with changes, as pairs of position and value. */
enum message {
    ASK,
    ANSWER,
    CHALLENGE,
    CHALLENGE_WITH_NONCE,
    SIGNATURE,
    BASE64,
    ANSWER_CHANGED,
    SIGNATURE_CHANGED,
    MESSAGES
};

int LLVMFuzzerInitialize(const int *argc, char ***argv);
int LLVMFuzzerTestOneInput(const uint8_t *data, size_t size);

static struct alr_verifier verifier;
static uint8_t binding[ALR_LOGIN_BINDING_BYTES];

/* world.c is not in this program. */
void fuzz_require(bool correct, const char *text)
{
    if (!correct) {
        (void)fprintf(stderr, "fuzz_login: %s\n", text);
        __builtin_trap();
    }
}

int LLVMFuzzerInitialize(const int *argc, char ***argv)
{
    (void)argc;
    (void)argv;
    fuzz_make_keys(&verifier);
    return 0;
}

static void change(struct alr_login_text *text, const uint8_t *changes, size_t size)
{
    const size_t length = strlen(text->data);
    for (size_t i = 0; i + 1 < size; i += 2) {
        if (changes[i + 1] != 0) {
            text->data[changes[i] % length] = (char)changes[i + 1];
        }
    }
}

static void base64(const char *text)
{
    uint8_t bytes[ALR_MAX_SALT_BYTES];
    size_t done = 0;
    if (alr_base64_read(text, strlen(text), bytes, sizeof bytes, &done)) {
        char again[ALR_MAX_LOGIN_BYTES];
        fuzz_require(alr_base64_write(bytes, done, again, sizeof again) && strcmp(text, again) == 0,
                     "Two texts have the same bytes.");
    }
}

/* The Target reads messages of a hostile Controller. */
static void read_answer(const struct alr_login_text *text, bool changes)
{
    static struct alr_login target;
    static struct alr_login controller;
    struct alr_login_text first;
    struct alr_login_text challenge;
    struct alr_login_text correct;
    struct alr_login_text out;
    fuzz_require(alr_login_ask(&controller, binding, &first) &&
                     alr_login_challenge(&target, binding, &verifier, &first, &challenge) &&
                     alr_login_answer(&controller, FUZZ_PASSWORD, &challenge, &correct),
                 "A correct login does not work.");
    struct alr_login_text in = changes ? correct : *text;
    if (changes) {
        change(&in, (const uint8_t *)text->data, strlen(text->data));
    }
    const bool same = strcmp(in.data, correct.data) == 0;
    const enum alr_login_check result = alr_login_accept(&target, &in, &out);
    fuzz_require((result == ALR_LOGIN_CORRECT) == same, "The result of the password check is wrong.");
    fuzz_require(result == ALR_LOGIN_BAD_MESSAGE || alr_login_answer_complete(&target, &in), "An answer was not counted.");
}

/* The Controller reads messages of a hostile Target. */
static void read_challenge(const struct alr_login_text *in, bool with_nonce)
{
    static struct alr_login controller;
    struct alr_login_text first;
    struct alr_login_text challenge = *in;
    struct alr_login_text out;
    fuzz_require(alr_login_ask(&controller, binding, &first), "The login does not start.");
    if (with_nonce) {
        /* The nonce of the Controller is after the last "=" of its message. */
        const int length = snprintf(challenge.data, sizeof challenge.data, "r=%s%.*s", strrchr(first.data, '=') + 1,
                                    ALR_MAX_LOGIN_BYTES / 2, in->data);
        fuzz_require(length > 0 && (size_t)length < sizeof challenge.data, "The challenge is too long.");
    }
    /* alr_scram_derive in secrets.c checks the salt and the number of iterations. */
    if (alr_login_answer(&controller, FUZZ_PASSWORD, &challenge, &out)) {
        fuzz_require(!alr_login_confirm(&controller, in), "A wrong signature is correct.");
    }
}

static void read_signature(const struct alr_login_text *changed, bool changes)
{
    static struct alr_login target;
    static struct alr_login controller;
    struct alr_login_text text;
    struct alr_login_text next;
    fuzz_require(alr_login_ask(&controller, binding, &text) &&
                     alr_login_challenge(&target, binding, &verifier, &text, &next) &&
                     alr_login_answer(&controller, FUZZ_PASSWORD, &next, &text) &&
                     alr_login_accept(&target, &text, &next) == ALR_LOGIN_CORRECT,
                 "A correct login does not work.");
    struct alr_login_text in = changes ? next : *changed;
    if (changes) {
        change(&in, (const uint8_t *)changed->data, strlen(changed->data));
    }
    fuzz_require(alr_login_confirm(&controller, &in) == (strcmp(in.data, next.data) == 0), "The signature check is wrong.");
}

int LLVMFuzzerTestOneInput(const uint8_t *data, size_t size)
{
    static struct alr_login login;
    struct alr_login_text in;
    struct alr_login_text out;
    if (size == 0 || size > ALR_MAX_LOGIN_BYTES) {
        return 0;
    }
    alr_copy(in.data, data + 1, size - 1);
    in.data[size - 1] = '\0';
    if (strlen(in.data) != size - 1) {
        return 0; /* logins.c and broker/login.c refuse it. fuzz_target.c shows this. */
    }
    fuzz_reset_random();
    switch (data[0] % MESSAGES) {
    case ASK:
        (void)alr_login_challenge(&login, binding, &verifier, &in, &out); /* Each result is correct. */
        break;
    case ANSWER:
    case ANSWER_CHANGED:
        read_answer(&in, data[0] % MESSAGES == ANSWER_CHANGED);
        break;
    case CHALLENGE:
    case CHALLENGE_WITH_NONCE:
        read_challenge(&in, data[0] % MESSAGES == CHALLENGE_WITH_NONCE);
        break;
    case SIGNATURE:
    case SIGNATURE_CHANGED:
        read_signature(&in, data[0] % MESSAGES == SIGNATURE_CHANGED);
        break;
    default:
        base64(in.data);
        break;
    }
    return 0;
}
