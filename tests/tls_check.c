/* Makes one TLS connection in memory and checks the result.
 *   tls_check <case>     exit code 0: the result is correct
 * In most cases, one side uses OpenSSL directly. It reports what the two sides agreed on, and it can
 * offer things that our own code never offers. */

#include <openssl/bio.h>
#include <openssl/err.h>
#include <openssl/evp.h>
#include <openssl/ssl.h>
#include <openssl/x509.h>
#include <stdbool.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "tls/tls.h"

enum { MAX_ROUNDS = 50, MESSAGE_BYTES = 5 };

struct peer_case {
    const char *name;
    const char *peer_groups;
    const char *peer_key; /* NULL: the peer has no key */
    enum alr_tls_role role; /* the role of our side */
    bool connects;
};

static const struct peer_case peer_cases[] = {
    {"target_accepts_post_quantum", "X25519MLKEM768:X25519", "ML-DSA-65", ALR_TLS_TARGET, true},
    {"controller_accepts_post_quantum", "X25519MLKEM768:X25519", "ML-DSA-65", ALR_TLS_CONTROLLER, true},
    {"target_refuses_classic_exchange", "X25519", "ML-DSA-65", ALR_TLS_TARGET, false},
    {"controller_refuses_classic_exchange", "X25519", "ML-DSA-65", ALR_TLS_CONTROLLER, false},
    {"target_refuses_classic_key", "X25519MLKEM768", "ED25519", ALR_TLS_TARGET, false},
    {"controller_refuses_classic_key", "X25519MLKEM768", "ED25519", ALR_TLS_CONTROLLER, false},
    {"target_refuses_missing_key", "X25519MLKEM768", NULL, ALR_TLS_TARGET, false},
};

/* The side that uses OpenSSL directly. */
struct peer {
    SSL_CTX *settings;
    SSL *session;
    BIO *network;
};

static int accept_certificate(X509_STORE_CTX *store, void *unused)
{
    (void)store;
    (void)unused;
    return 1;
}

static bool peer_use_key(SSL_CTX *settings, const char *type)
{
    EVP_PKEY *key = EVP_PKEY_Q_keygen(NULL, NULL, type);
    X509 *certificate = X509_new();
    bool ok = key != NULL && certificate != NULL && X509_set_version(certificate, X509_VERSION_3) == 1 &&
              X509_gmtime_adj(X509_getm_notBefore(certificate), 0) != NULL &&
              X509_gmtime_adj(X509_getm_notAfter(certificate), 3600) != NULL &&
              X509_set_pubkey(certificate, key) == 1 && X509_sign(certificate, key, NULL) != 0 &&
              SSL_CTX_use_certificate(settings, certificate) == 1 &&
              SSL_CTX_use_PrivateKey(settings, key) == 1;
    X509_free(certificate);
    EVP_PKEY_free(key);
    return ok;
}

static bool peer_open(struct peer *peer, const struct peer_case *test)
{
    bool is_client = test->role == ALR_TLS_TARGET;
    BIO *inner = NULL;
    peer->settings = SSL_CTX_new(is_client ? TLS_client_method() : TLS_server_method());
    if (peer->settings == NULL || SSL_CTX_set1_groups_list(peer->settings, test->peer_groups) != 1 ||
        (test->peer_key != NULL && !peer_use_key(peer->settings, test->peer_key))) {
        return false;
    }
    SSL_CTX_set_verify(peer->settings, SSL_VERIFY_PEER, NULL);
    SSL_CTX_set_cert_verify_callback(peer->settings, accept_certificate, NULL);
    peer->session = SSL_new(peer->settings);
    if (peer->session == NULL || BIO_new_bio_pair(&inner, 0, &peer->network, 0) != 1) {
        return false;
    }
    SSL_set_bio(peer->session, inner, inner);
    if (is_client) {
        SSL_set_connect_state(peer->session);
    } else {
        SSL_set_accept_state(peer->session);
    }
    return true;
}

static void peer_close(struct peer *peer)
{
    SSL_free(peer->session);
    (void)BIO_free(peer->network); /* NULL is permitted. */
    SSL_CTX_free(peer->settings);
}

/* Moves all bytes that wait. The buffer of the receiver is empty and large enough. */
static void exchange_with_peer(struct alr_tls *tls, struct peer *peer)
{
    static uint8_t data[64 * 1024];
    size_t size = alr_tls_take(tls, data, sizeof data);
    if (size > 0) {
        (void)BIO_write(peer->network, data, (int)size); /* A lost byte fails the connection. */
    }
    int received = BIO_read(peer->network, data, 8 * 1024);
    if (received > 0) {
        (void)alr_tls_put(tls, data, (size_t)received); /* A lost byte fails the connection. */
    }
}

static bool same_text(const char *what, const char *actual, const char *expected)
{
    if (actual != NULL && strcmp(actual, expected) == 0) {
        return true;
    }
    (void)fprintf(stderr, "%s: %s, expected %s\n", what, actual != NULL ? actual : "none", expected);
    return false;
}

/* What the peer reports. */
static bool is_post_quantum(SSL *session)
{
    const char *signature = NULL;
    if (SSL_get0_peer_signature_name(session, &signature) != 1) {
        signature = NULL;
    }
    return same_text("version", SSL_get_version(session), "TLSv1.3") &&
           same_text("key exchange", SSL_get0_group_name(session), "X25519MLKEM768") &&
           same_text("signature", signature, "mldsa65");
}

static bool send_to_peer(struct alr_tls *tls, struct peer *peer)
{
    uint8_t data[MESSAGE_BYTES] = {0};
    size_t done = 0;
    if (alr_tls_write(tls, (const uint8_t *)"hello", MESSAGE_BYTES, &done) != ALR_TLS_OK) {
        return false;
    }
    exchange_with_peer(tls, peer);
    return SSL_read_ex(peer->session, data, sizeof data, &done) == 1 && done == MESSAGE_BYTES &&
           memcmp(data, "hello", MESSAGE_BYTES) == 0;
}

static bool check_with_peer(struct alr_tls *tls, struct peer *peer, bool connects)
{
    enum alr_tls_status status = ALR_TLS_WAIT;
    int peer_result = 0;
    for (int round = 0; round < MAX_ROUNDS && (status == ALR_TLS_WAIT || peer_result != 1); round++) {
        status = alr_tls_handshake(tls);
        exchange_with_peer(tls, peer);
        peer_result = SSL_do_handshake(peer->session);
        exchange_with_peer(tls, peer);
    }
    if (!connects) {
        return status == ALR_TLS_FAILED;
    }
    return status == ALR_TLS_OK && peer_result == 1 && is_post_quantum(peer->session) &&
           send_to_peer(tls, peer);
}

static bool run_peer_case(const struct peer_case *test)
{
    struct alr_tls_identity identity = {0};
    struct alr_tls_context context = {0};
    struct alr_tls tls = {0};
    struct peer peer = {0};
    bool ok = alr_tls_identity_create(&identity) && alr_tls_context_open(&context, test->role, &identity) &&
              alr_tls_open(&tls, &context) && peer_open(&peer, test) &&
              check_with_peer(&tls, &peer, test->connects);
    peer_close(&peer);
    alr_tls_close(&tls);
    alr_tls_context_close(&context);
    alr_tls_identity_free(&identity);
    return ok;
}

/* One end of a connection between two sides that both use our code. */
struct side {
    struct alr_tls_identity identity;
    struct alr_tls_context context;
    struct alr_tls tls;
};

static bool side_open(struct side *side, enum alr_tls_role role)
{
    return alr_tls_identity_create(&side->identity) &&
           alr_tls_context_open(&side->context, role, &side->identity) &&
           alr_tls_open(&side->tls, &side->context);
}

static void side_close(struct side *side)
{
    alr_tls_close(&side->tls);
    alr_tls_context_close(&side->context);
    alr_tls_identity_free(&side->identity);
}

static bool move_bytes(struct alr_tls *from, struct alr_tls *to)
{
    /* Small steps, as from a slow network. */
    uint8_t data[1000];
    for (int step = 0; step < MAX_ROUNDS; step++) {
        size_t size = alr_tls_take(from, data, sizeof data);
        if (size == 0) {
            return true;
        }
        if (alr_tls_put(to, data, size) != size) {
            return false;
        }
    }
    return false;
}

static bool send_message(struct alr_tls *from, struct alr_tls *to, const char *text)
{
    uint8_t data[MESSAGE_BYTES] = {0};
    size_t done = 0;
    return alr_tls_write(from, (const uint8_t *)text, MESSAGE_BYTES, &done) == ALR_TLS_OK &&
           done == MESSAGE_BYTES && move_bytes(from, to) &&
           alr_tls_read(to, data, sizeof data, &done) == ALR_TLS_OK && done == MESSAGE_BYTES &&
           memcmp(data, text, MESSAGE_BYTES) == 0 &&
           alr_tls_read(to, data, sizeof data, &done) == ALR_TLS_WAIT;
}

/* <seen> has the key ID of <other>. */
static bool sees_key(const struct alr_tls *seen, const struct side *other)
{
    uint8_t actual[ALR_TLS_KEY_ID_BYTES] = {0};
    uint8_t expected[ALR_TLS_KEY_ID_BYTES] = {1};
    return alr_tls_peer_id(seen, actual) && alr_tls_identity_id(&other->identity, expected) &&
           memcmp(actual, expected, sizeof actual) == 0;
}

static bool same_binding(const struct alr_tls *first, const struct alr_tls *second)
{
    uint8_t one[ALR_TLS_BINDING_BYTES] = {0};
    uint8_t other[ALR_TLS_BINDING_BYTES] = {1};
    return alr_tls_binding(first, one) && alr_tls_binding(second, other) &&
           memcmp(one, other, sizeof one) == 0;
}

static bool connect_sides(struct side *controller, struct side *target)
{
    enum alr_tls_status first = ALR_TLS_WAIT;
    enum alr_tls_status second = ALR_TLS_WAIT;
    for (int round = 0; round < MAX_ROUNDS && (first == ALR_TLS_WAIT || second == ALR_TLS_WAIT); round++) {
        first = alr_tls_handshake(&controller->tls);
        if (!move_bytes(&controller->tls, &target->tls)) {
            return false;
        }
        second = alr_tls_handshake(&target->tls);
        if (!move_bytes(&target->tls, &controller->tls)) {
            return false;
        }
    }
    return first == ALR_TLS_OK && second == ALR_TLS_OK;
}

static bool run_both_sides(void)
{
    struct side controller = {0};
    struct side target = {0};
    bool ok = side_open(&controller, ALR_TLS_CONTROLLER) && side_open(&target, ALR_TLS_TARGET) &&
              connect_sides(&controller, &target) && sees_key(&controller.tls, &target) &&
              sees_key(&target.tls, &controller) && !sees_key(&target.tls, &target) &&
              same_binding(&controller.tls, &target.tls) && !alr_tls_is_login(&target.tls) &&
              send_message(&controller.tls, &target.tls, "hello") &&
              send_message(&target.tls, &controller.tls, "reply");
    side_close(&controller);
    side_close(&target);
    return ok;
}

static bool run_case(const char *name)
{
    if (strcmp(name, "controller_and_target") == 0) {
        return run_both_sides();
    }
    for (size_t i = 0; i < sizeof peer_cases / sizeof peer_cases[0]; i++) {
        if (strcmp(name, peer_cases[i].name) == 0) {
            return run_peer_case(&peer_cases[i]);
        }
    }
    (void)fprintf(stderr, "unknown case\n"); /* The exit code reports the error. */
    return false;
}

int main(int argc, char *argv[])
{
    if (argc != 2) {
        (void)fprintf(stderr, "usage: tls_check <case>\n"); /* The exit code reports the error. */
        return EXIT_FAILURE;
    }
    bool ok = run_case(argv[1]);
    if (!ok) {
        ERR_print_errors_fp(stderr);
    }
    return ok ? EXIT_SUCCESS : EXIT_FAILURE;
}
