#ifndef ALR_ACCESS_LOGIN_H
#define ALR_ACCESS_LOGIN_H

/* The messages of a login with the Tools Password: SCRAM-SHA-256-PLUS with tls-exporter (RFC 9266).
 * This module has no network code.
 *
 *   Controller                          Target
 *   alr_login_ask           ->
 *                           <-          alr_login_challenge
 *   alr_login_answer        ->
 *                           <-          alr_login_accept
 *   alr_login_confirm */

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#include "access/password.h"
#include "access/scram.h"
#include "common/limits.h"

#define ALR_LOGIN_BINDING_BYTES 32U

/* A text of one message. It ends with a null character. */
struct alr_login_text {
    char data[ALR_MAX_LOGIN_BYTES + 1];
};

/* Why the Target refuses a login. */
enum alr_login_refusal {
    ALR_REFUSAL_WRONG_PASSWORD = 1,
    /* After too many wrong passwords. The message has the number of seconds to wait. */
    ALR_REFUSAL_WAIT = 2,
    ALR_REFUSAL_NO_PASSWORD = 3,
    ALR_REFUSAL_FAILED = 4
};
enum { ALR_REFUSAL_BYTES = 8 };

/* One login. Clear it after use with alr_tls_clear. */
struct alr_login {
    uint8_t binding[ALR_LOGIN_BINDING_BYTES];
    struct alr_verifier verifier;                /* Target only */
    uint8_t server_key[ALR_SCRAM_KEY_BYTES];     /* Controller only */
    struct alr_login_text first;                 /* The first message of the Controller, without its header. */
    struct alr_login_text answer;                /* The start of the last message of the Controller. */
    char transcript[ALR_LOGIN_TRANSCRIPT_BYTES]; /* The AuthMessage of the standard. */
    size_t transcript_size;
};

enum alr_login_check {
    ALR_LOGIN_CORRECT,
    ALR_LOGIN_WRONG_PASSWORD,
    /* The message has a wrong form, or it belongs to another connection. */
    ALR_LOGIN_BAD_MESSAGE
};

/* <binding> comes from alr_tls_binding. It ties the login to this TLS connection. */
bool alr_login_ask(struct alr_login *login, const uint8_t binding[ALR_LOGIN_BINDING_BYTES],
                   struct alr_login_text *out);
bool alr_login_challenge(struct alr_login *login, const uint8_t binding[ALR_LOGIN_BINDING_BYTES],
                         const struct alr_verifier *verifier, const struct alr_login_text *in,
                         struct alr_login_text *out);
/* Returns false if the challenge would help the other side to guess the password. */
bool alr_login_answer(struct alr_login *login, const char *password, const struct alr_login_text *in,
                      struct alr_login_text *out);
/* Checks only the form of the answer. So the caller can count the try before it checks the password. */
bool alr_login_answer_complete(const struct alr_login *login, const struct alr_login_text *in);
enum alr_login_check alr_login_accept(const struct alr_login *login, const struct alr_login_text *in,
                                      struct alr_login_text *out);
/* True if the Target knows the password too. */
bool alr_login_confirm(const struct alr_login *login, const struct alr_login_text *in);

#endif
