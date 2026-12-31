#include "target/logins.h"

#include <assert.h>
#include <string.h>

#include "access/identity.h"
#include "access/login.h"
#include "access/password.h"
#include "common/bytes.h"
#include "target/controllers.h"
#include "target/login_delay.h"

struct place {
    bool challenged; /* The next message is the last one of the Controller. */
    struct alr_login login;
};

static struct place places[ALR_LOGIN_PLACES];
static const char *state_folder;

bool alr_logins_start(const char *folder, uint64_t now)
{
    assert(folder != NULL);
    uint32_t seconds = 0;
    state_folder = folder;
    return alr_login_delay(folder, now, &seconds);
}

void alr_logins_open(size_t place, struct alr_secure *secure)
{
    assert(place < ALR_LOGIN_PLACES && secure != NULL);
    places[place].challenged = false;
    alr_secure_login(secure);
}

void alr_logins_close(size_t place)
{
    assert(place < ALR_LOGIN_PLACES);
    alr_tls_clear(&places[place], sizeof places[place]);
}

static void refuse(struct alr_secure *secure, enum alr_login_refusal reason, uint32_t seconds, uint64_t now)
{
    uint8_t message[ALR_REFUSAL_BYTES] = {(uint8_t)reason};
    alr_put_u32(message + 4, seconds);
    alr_secure_login_send(secure, ALR_LOGIN_REFUSED, message, sizeof message, now);
    alr_secure_stop(secure, "The login was refused.", now);
}

static void send_text(struct alr_secure *secure, const struct alr_login_text *text, uint64_t now)
{
    alr_secure_login_send(secure, ALR_LOGIN_TEXT, text->data, strlen(text->data), now);
}

/* Refuses the login if the Target must wait. */
static bool permitted(struct alr_secure *secure, uint64_t now)
{
    uint32_t seconds = 0;
    if (!alr_login_delay(state_folder, now, &seconds)) {
        refuse(secure, ALR_REFUSAL_FAILED, 0, now);
        return false;
    }
    if (seconds > 0) {
        refuse(secure, ALR_REFUSAL_WAIT, seconds, now);
        return false;
    }
    return true;
}

static void challenge(struct place *place, struct alr_secure *secure, const struct alr_login_text *in,
                      uint64_t now)
{
    uint8_t binding[ALR_TLS_BINDING_BYTES];
    struct alr_verifier verifier;
    struct alr_login_text out;
    const enum alr_file_status status = alr_password_load(state_folder, &verifier);
    if (status != ALR_FILE_OK) {
        refuse(secure, status == ALR_FILE_MISSING ? ALR_REFUSAL_NO_PASSWORD : ALR_REFUSAL_FAILED, 0, now);
    } else if (!alr_tls_binding(&secure->tls, binding) ||
               !alr_login_challenge(&place->login, binding, &verifier, in, &out)) {
        refuse(secure, ALR_REFUSAL_FAILED, 0, now);
    } else {
        place->challenged = true;
        send_text(secure, &out, now);
    }
    alr_tls_clear(&verifier, sizeof verifier);
}

static void finish(struct place *place, struct alr_secure *secure, const struct alr_login_text *in,
                   uint64_t now)
{
    uint8_t id[ALR_TLS_KEY_ID_BYTES];
    struct alr_login_text out;
    /* A message with a wrong form tells nothing about the password, so it does not count. */
    if (!alr_login_answer_complete(&place->login, in) || !alr_tls_peer_id(&secure->tls, id) ||
        !alr_login_delay_count(state_folder, now)) {
        refuse(secure, ALR_REFUSAL_FAILED, 0, now);
        return;
    }
    const enum alr_login_check check = alr_login_accept(&place->login, in, &out);
    if (check != ALR_LOGIN_CORRECT) {
        refuse(secure, check == ALR_LOGIN_WRONG_PASSWORD ? ALR_REFUSAL_WRONG_PASSWORD : ALR_REFUSAL_FAILED,
               0, now);
        return;
    }
    const bool has_access = alr_trusted(state_folder, ALR_TRUSTED_CONTROLLERS, id);
    if (!alr_login_delay_clear(state_folder) || !alr_trust(state_folder, ALR_TRUSTED_CONTROLLERS, id)) {
        refuse(secure, ALR_REFUSAL_FAILED, 0, now);
        return;
    }
    if (!has_access) {
        alr_controllers_added(id);
    }
    send_text(secure, &out, now);
    alr_secure_stop(secure, "The login is complete.", now);
}

bool alr_logins_step(size_t place, struct alr_secure *secure, uint64_t now)
{
    assert(place < ALR_LOGIN_PLACES && secure != NULL);
    struct alr_login_text in;
    uint8_t kind = 0;
    size_t size = 0;
    if (secure->phase != ALR_SECURE_LOGIN || !alr_secure_login_take(secure, &kind, in.data, &size)) {
        return false;
    }
    in.data[size] = '\0';
    if (kind != ALR_LOGIN_TEXT || strlen(in.data) != size) {
        refuse(secure, ALR_REFUSAL_FAILED, 0, now);
    } else if (permitted(secure, now)) {
        /* The delay is checked for each message, because many logins can run at the same time. */
        if (places[place].challenged) {
            finish(&places[place], secure, &in, now);
        } else {
            challenge(&places[place], secure, &in, now);
        }
    }
    return true;
}
