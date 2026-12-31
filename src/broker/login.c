#include "broker/login.h"

#include <assert.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "access/identity.h"
#include "access/login.h"
#include "access/password.h"
#include "common/address.h"
#include "common/bytes.h"
#include "common/known_targets.h"
#include "common/program.h"
#include "common/safe_text.h"
#include "link/secure.h"
#include "platform/io.h"
#include "platform/terminal.h"

struct goal {
    const char *folder;
    struct alr_address address;
    const char *key;   /* The Target must have this key. NULL: any key. */
    const char *wrong; /* The text of the error for another key. */
};

/* One more character shows that a password is too long. */
enum { PASSWORD_BYTES = ALR_MAX_PASSWORD_CHARS + 2, TEXT_BYTES = 256 };

enum outcome {
    RUNNING,
    DONE,
    TRY_AGAIN, /* The person typed a wrong password. */
    STOP
};

struct attempt {
    enum outcome outcome;
    bool answered;
    struct alr_login login;
    char text[TEXT_BYTES]; /* Why it did not work. */
};

static struct alr_secure secure;
static struct alr_stream unused_streams[1]; /* A login has no streams, but the connection needs a pool. */

static void end_with(struct attempt *attempt, enum outcome outcome, const char *text)
{
    attempt->outcome = outcome;
    /* A text that is too long is cut. */
    (void)snprintf(attempt->text, sizeof attempt->text, "%s", text);
    alr_safe_text(attempt->text, ALR_SAFE_SENTENCE); /* A window shows it. */
}

static void send_text(const struct alr_login_text *text, uint64_t now)
{
    alr_secure_login_send(&secure, ALR_LOGIN_TEXT, text->data, strlen(text->data), now);
}

/* A different PC gets no login message, because it could use one to guess the password. */
static bool expected_key(const struct goal *goal)
{
    uint8_t id[ALR_TLS_KEY_ID_BYTES];
    char key[ALR_KEY_TEXT_BYTES];
    if (goal->key == NULL) {
        return true;
    }
    if (!alr_tls_peer_id(&secure.tls, id)) {
        return false;
    }
    alr_key_text(id, key);
    return strcmp(key, goal->key) == 0;
}

static void ask(struct attempt *attempt, const struct goal *goal, uint64_t now)
{
    uint8_t binding[ALR_TLS_BINDING_BYTES];
    struct alr_login_text out;
    if (!alr_tls_is_login(&secure.tls)) {
        end_with(attempt, STOP, "The Target Tool does not support this login. Its version is possibly too old.");
        return;
    }
    if (!expected_key(goal)) {
        end_with(attempt, STOP, goal->wrong);
        return;
    }
    alr_secure_login(&secure);
    if (!alr_tls_binding(&secure.tls, binding) || !alr_login_ask(&attempt->login, binding, &out)) {
        end_with(attempt, STOP, "The login cannot start.");
        return;
    }
    send_text(&out, now);
}

static void on_refused(struct attempt *attempt, const uint8_t *data, size_t size)
{
    const uint8_t reason = size == ALR_REFUSAL_BYTES ? data[0] : (uint8_t)ALR_REFUSAL_FAILED;
    switch (reason) {
    case ALR_REFUSAL_WRONG_PASSWORD:
        end_with(attempt, TRY_AGAIN, "The Tools Password is wrong.");
        break;
    case ALR_REFUSAL_WAIT:
        attempt->outcome = STOP;
        /* The text always fits. */
        (void)snprintf(attempt->text, sizeof attempt->text,
                       "The Target got too many wrong passwords. It refuses new Controllers for %u seconds.",
                       (unsigned int)alr_get_u32(data + 4));
        break;
    case ALR_REFUSAL_NO_PASSWORD:
        end_with(attempt, STOP, "The Target has no Tools Password. Set it on the Target first.");
        break;
    default:
        end_with(attempt, STOP, "The Target could not complete the login.");
        break;
    }
}

static bool save_target(const struct goal *goal)
{
    uint8_t id[ALR_TLS_KEY_ID_BYTES];
    char key[ALR_KEY_TEXT_BYTES];
    if (!alr_tls_peer_id(&secure.tls, id) || !alr_trust(goal->folder, ALR_TRUSTED_TARGETS, id)) {
        return false;
    }
    alr_key_text(id, key);
    return alr_known_seen(goal->folder, key, &goal->address, true);
}

static void on_confirmed(struct attempt *attempt, const struct goal *goal, const struct alr_login_text *in)
{
    if (!alr_login_confirm(&attempt->login, in)) {
        end_with(attempt, STOP,
                 "The Target does not know the Tools Password. It is possibly a false Target. "
                 "The Controller did not save its key.");
    } else if (!save_target(goal)) {
        end_with(attempt, STOP, "The state folder cannot be used.");
    } else {
        attempt->outcome = DONE;
    }
}

/* Returns true if a message was there. */
static bool on_message(struct attempt *attempt, const struct goal *goal, const char *password, uint64_t now)
{
    struct alr_login_text in;
    struct alr_login_text out;
    uint8_t kind = 0;
    size_t size = 0;
    if (!alr_secure_login_take(&secure, &kind, in.data, &size)) {
        return false;
    }
    in.data[size] = '\0';
    if (kind == ALR_LOGIN_REFUSED) {
        on_refused(attempt, (const uint8_t *)in.data, size);
    } else if (kind != ALR_LOGIN_TEXT || strlen(in.data) != size) {
        end_with(attempt, STOP, "The Target sent a wrong login message.");
    } else if (attempt->answered) {
        on_confirmed(attempt, goal, &in);
    } else if (secure.phase != ALR_SECURE_LOGIN || !alr_login_answer(&attempt->login, password, &in, &out)) {
        end_with(attempt, STOP, "The Target asked for an unsafe login. It is possibly a false Target.");
    } else {
        attempt->answered = true;
        send_text(&out, now);
    }
    return true;
}

static void log_in(struct attempt *attempt, const struct goal *goal, const struct alr_tls_context *tls,
                   const char *password)
{
    struct alr_io *io = alr_io_connect_tcp(goal->address.host, goal->address.port);
    attempt->outcome = RUNNING;
    attempt->answered = false;
    if (io == NULL || !alr_secure_open(&secure, io, tls, unused_streams, 1, alr_platform_now_ms())) {
        end_with(attempt, STOP, "The connection cannot start.");
        return;
    }
    /* The connection has a time limit, so this loop ends. */
    while (attempt->outcome == RUNNING) {
        const uint64_t now = alr_platform_now_ms();
        bool moved = alr_secure_step(&secure, now);
        if (secure.phase == ALR_SECURE_CHECK_KEY) {
            ask(attempt, goal, now);
            moved = true;
        }
        /* The last message can be here after the Target closed the connection. */
        moved = on_message(attempt, goal, password, now) || moved;
        if (attempt->outcome == RUNNING && secure.phase == ALR_SECURE_CLOSED) {
            end_with(attempt, STOP, secure.reason == NULL ? "The connection was lost." : secure.reason);
        }
        if (attempt->outcome == RUNNING) {
            alr_io_wait(moved ? 0 : ALR_LOOP_MS);
        }
    }
    alr_secure_close(&secure);
    alr_tls_clear(&attempt->login, sizeof attempt->login);
}

static void run_tries(struct attempt *attempt, const struct goal *goal, const struct alr_tls_context *tls)
{
    char password[PASSWORD_BYTES];
    end_with(attempt, STOP, "Nobody typed the Tools Password.");
    for (int i = 0; i < ALR_PASSWORD_TRIES; i++) {
        if (!alr_terminal_ask("Tools Password: ", password, sizeof password)) {
            break; /* The text of the last try stays. */
        }
        const char *problem = alr_password_problem(password);
        if (problem != NULL) {
            end_with(attempt, TRY_AGAIN, problem); /* It cannot be correct, so the Target does not count it. */
        } else {
            log_in(attempt, goal, tls, password);
        }
        alr_tls_clear(password, sizeof password);
        if (attempt->outcome != TRY_AGAIN) {
            break;
        }
        alr_terminal_tell(attempt->text);
        alr_terminal_tell("\n");
    }
    alr_tls_clear(password, sizeof password);
}

static bool open_tls(const char *folder, struct alr_tls_context *tls)
{
    struct alr_tls_identity identity;
    if (!alr_identity_open(folder, &identity)) {
        return false;
    }
    bool ready = alr_tls_context_open(tls, ALR_TLS_CONTROLLER, &identity);
    alr_tls_identity_free(&identity);
    if (ready && !alr_tls_context_login(tls)) {
        alr_tls_context_close(tls);
        ready = false;
    }
    return ready;
}

static void introduce(const char *target, bool different)
{
    alr_terminal_tell("alr connects this PC to the Target ");
    alr_terminal_tell(target);
    alr_terminal_tell(".\nThe AI agent cannot see what you type here.\n\n");
    if (different) {
        alr_terminal_tell("WARNING: Before, another PC had this address. Type the password only if you want to\n"
                          "use the PC that has the address now.\n\n");
    }
}

int alr_login_run(const char *folder, const char *target, bool window, bool different)
{
    assert(folder != NULL && target != NULL);
    static struct attempt attempt;
    struct goal goal = {.folder = folder};
    struct alr_known_target known;
    struct alr_tls_context tls;
    if (!alr_io_start()) {
        return alr_program_error("The network functions cannot start.");
    }
    const char *problem = alr_known_resolve(folder, target, strlen(target), &goal.address, &known);
    if (problem != NULL) {
        return alr_program_error(problem);
    }
    /* A name means one key. An address can get another one, but only after a warning. */
    const bool is_name = alr_name_valid(target, strlen(target));
    goal.key = known.key[0] != '\0' && (is_name || !different) ? known.key : NULL;
    goal.wrong = is_name ? "A different PC answers at the address of this name. If it is correct, use its IP address."
                         : "A different PC answers at this address. It got no login. If it is correct, use alr connect "
                           "again, or this command in a terminal: alr-broker login-different <address>";
    if (!open_tls(folder, &tls)) {
        return alr_program_error("The key file in the state folder cannot be used.");
    }
    if (!alr_terminal_open()) {
        alr_tls_context_close(&tls);
        alr_io_stop();
        return alr_program_error("A person must run this command in a terminal.");
    }
    introduce(target, different);
    run_tries(&attempt, &goal, &tls);
    if (attempt.outcome != DONE && window) {
        char enter[2];
        alr_terminal_tell(attempt.text);
        /* The answer has no meaning. The person can read the text before the window closes. */
        (void)alr_terminal_ask("\nPress Enter to close this window.", enter, sizeof enter);
    }
    alr_terminal_close();
    alr_tls_context_close(&tls);
    alr_io_stop();
    return attempt.outcome == DONE ? EXIT_SUCCESS : alr_program_error(attempt.text);
}
