#include "tls/tls.h"

#include <assert.h>
#include <limits.h>
#include <openssl/bio.h>
#include <openssl/crypto.h>
#include <openssl/err.h>
#include <openssl/evp.h>
#include <openssl/pem.h>
#include <openssl/ssl.h>
#include <openssl/x509.h>
#include <string.h>

#include "common/limits.h"

#define KEY_TYPE "ML-DSA-65"
#define BINDING_LABEL "EXPORTER-Channel-Binding"

/* The ALPN list of a login. The first byte is the length of the name. */
static const unsigned char login_protocol[] = "\013alr-login/1";
enum { LOGIN_PROTOCOL_BYTES = sizeof login_protocol - 1 };

/* Completes an identity that has only a key. After an error it frees the key too. */
static bool make_certificate(struct alr_tls_identity *identity)
{
    identity->certificate = X509_new();
    X509 *certificate = identity->certificate;
    if (identity->key == NULL || certificate == NULL) {
        alr_tls_identity_free(identity);
        return false;
    }
    /* TLS needs a certificate, but only its key has a meaning. The dates let it work with a wrong clock.
     * The digest is NULL because ML-DSA has its own. */
    X509_NAME *name = X509_get_subject_name(certificate);
    if (X509_set_version(certificate, X509_VERSION_3) != 1 ||
        ASN1_INTEGER_set(X509_get_serialNumber(certificate), 1) != 1 ||
        ASN1_TIME_set_string_X509(X509_getm_notBefore(certificate), "19700101000000Z") != 1 ||
        ASN1_TIME_set_string_X509(X509_getm_notAfter(certificate), "99991231235959Z") != 1 ||
        X509_NAME_add_entry_by_txt(name, "CN", MBSTRING_ASC, (const unsigned char *)"alr", -1, -1,
                                   0) != 1 ||
        X509_set_issuer_name(certificate, name) != 1 ||
        X509_set_pubkey(certificate, identity->key) != 1 ||
        X509_sign(certificate, identity->key, NULL) == 0) {
        alr_tls_identity_free(identity);
        return false;
    }
    return true;
}

bool alr_tls_identity_create(struct alr_tls_identity *identity)
{
    assert(identity != NULL);
    identity->key = EVP_PKEY_Q_keygen(NULL, NULL, KEY_TYPE);
    return make_certificate(identity);
}

size_t alr_tls_identity_save(const struct alr_tls_identity *identity, uint8_t *pem, size_t size)
{
    assert(identity != NULL && identity->key != NULL && pem != NULL);
    size_t done = 0;
    BIO *memory = BIO_new(BIO_s_secmem());
    if (memory == NULL) {
        return 0;
    }
    if (PEM_write_bio_PrivateKey(memory, identity->key, NULL, NULL, 0, NULL, NULL) != 1 ||
        BIO_pending(memory) <= 0 || (size_t)BIO_pending(memory) > size ||
        BIO_read_ex(memory, pem, size, &done) != 1) {
        done = 0;
    }
    (void)BIO_free(memory); /* It fails only for NULL. */
    return done;
}

bool alr_tls_identity_load(struct alr_tls_identity *identity, const uint8_t *pem, size_t size)
{
    assert(identity != NULL && pem != NULL && size <= INT_MAX);
    identity->certificate = NULL;
    identity->key = NULL;
    BIO *memory = BIO_new_mem_buf(pem, (int)size);
    if (memory == NULL) {
        return false;
    }
    identity->key = PEM_read_bio_PrivateKey(memory, NULL, NULL, NULL);
    (void)BIO_free(memory); /* It fails only for NULL. */
    if (identity->key != NULL && EVP_PKEY_is_a(identity->key, KEY_TYPE) != 1) {
        alr_tls_identity_free(identity);
        return false;
    }
    return make_certificate(identity);
}

void alr_tls_clear(void *data, size_t size)
{
    OPENSSL_cleanse(data, size);
}

void alr_tls_identity_free(struct alr_tls_identity *identity)
{
    assert(identity != NULL);

    X509_free(identity->certificate);
    EVP_PKEY_free(identity->key);
    identity->certificate = NULL;
    identity->key = NULL;
}

static bool key_id(const X509 *certificate, uint8_t id[ALR_TLS_KEY_ID_BYTES])
{
    unsigned int size = 0;
    assert(EVP_MD_get_size(EVP_sha256()) == (int)ALR_TLS_KEY_ID_BYTES);
    return certificate != NULL && X509_pubkey_digest(certificate, EVP_sha256(), id, &size) == 1 &&
           size == ALR_TLS_KEY_ID_BYTES;
}

bool alr_tls_identity_id(const struct alr_tls_identity *identity, uint8_t id[ALR_TLS_KEY_ID_BYTES])
{
    assert(identity != NULL);
    assert(id != NULL);
    return key_id(identity->certificate, id);
}

/* OpenSSL looks for a certificate authority, but we have none. TLS checks that the other side has the
 * private key, and the caller of this module checks the key ID. */
static int accept_certificate(X509_STORE_CTX *store, void *unused)
{
    (void)unused; /* OpenSSL sets the parameters of this callback. */
    X509_STORE_CTX_set_error(store, X509_V_OK);
    return 1;
}

/* A normal connection has no ALPN list. The parameters come from OpenSSL. */
static int select_protocol(SSL *session, const unsigned char **name, unsigned char *length,
                           const unsigned char *list, unsigned int size, void *unused)
{
    (void)session;
    (void)unused;
    if (size != LOGIN_PROTOCOL_BYTES || memcmp(list, login_protocol, LOGIN_PROTOCOL_BYTES) != 0) {
        return SSL_TLSEXT_ERR_NOACK;
    }
    *name = login_protocol + 1;
    *length = login_protocol[0];
    return SSL_TLSEXT_ERR_OK;
}

/* The rules for the other side. Each list has one entry, so the other side cannot choose a weaker one. */
static bool set_rules(SSL_CTX *settings)
{
    SSL_CTX_set_verify(settings, SSL_VERIFY_PEER | SSL_VERIFY_FAIL_IF_NO_PEER_CERT, NULL);
    SSL_CTX_set_cert_verify_callback(settings, accept_certificate, NULL);
    SSL_CTX_set_max_cert_list(settings, ALR_TLS_MAX_CERTIFICATE_BYTES);
    /* Each connection does a full handshake, so nothing of an old one is kept. */
    (void)SSL_CTX_set_session_cache_mode(settings, SSL_SESS_CACHE_OFF); /* It returns the old mode. */
    /* The caller can move its data to another address between two tries. */
    (void)SSL_CTX_set_mode(settings, SSL_MODE_ENABLE_PARTIAL_WRITE | SSL_MODE_ACCEPT_MOVING_WRITE_BUFFER);
    return SSL_CTX_set_min_proto_version(settings, TLS1_3_VERSION) == 1 &&
           SSL_CTX_set_max_proto_version(settings, TLS1_3_VERSION) == 1 &&
           SSL_CTX_set_ciphersuites(settings, "TLS_AES_256_GCM_SHA384") == 1 &&
           SSL_CTX_set1_groups_list(settings, "X25519MLKEM768") == 1 &&
           SSL_CTX_set1_sigalgs_list(settings, "mldsa65") == 1 && SSL_CTX_set_num_tickets(settings, 0) == 1;
}

bool alr_tls_context_open(struct alr_tls_context *context, enum alr_tls_role role,
                          const struct alr_tls_identity *identity)
{
    assert(context != NULL);
    assert(identity != NULL);

    context->role = role;
    context->settings = SSL_CTX_new(role == ALR_TLS_TARGET ? TLS_server_method() : TLS_client_method());
    SSL_CTX *settings = context->settings;
    if (settings == NULL) {
        return false;
    }
    if (!set_rules(settings) || SSL_CTX_use_certificate(settings, identity->certificate) != 1 ||
        SSL_CTX_use_PrivateKey(settings, identity->key) != 1) {
        alr_tls_context_close(context);
        return false;
    }
    if (role == ALR_TLS_TARGET) {
        SSL_CTX_set_alpn_select_cb(settings, select_protocol, NULL);
    }
    return true;
}

bool alr_tls_context_login(struct alr_tls_context *context)
{
    assert(context != NULL && context->role == ALR_TLS_CONTROLLER);
    /* This function returns 0 after success. */
    return SSL_CTX_set_alpn_protos(context->settings, login_protocol, LOGIN_PROTOCOL_BYTES) == 0;
}

void alr_tls_context_close(struct alr_tls_context *context)
{
    assert(context != NULL);
    SSL_CTX_free(context->settings);
    context->settings = NULL;
}

bool alr_tls_open(struct alr_tls *tls, const struct alr_tls_context *context)
{
    assert(tls != NULL);
    assert(context != NULL);

    BIO *inner = NULL;
    tls->failed = false;
    tls->network = NULL;
    tls->session = SSL_new(context->settings);
    if (tls->session == NULL ||
        BIO_new_bio_pair(&inner, ALR_TLS_BUFFER_BYTES, &tls->network, ALR_TLS_BUFFER_BYTES) != 1) {
        alr_tls_close(tls);
        return false;
    }
    SSL_set_bio(tls->session, inner, inner); /* The session owns <inner> now. */
    if (context->role == ALR_TLS_TARGET) {
        SSL_set_accept_state(tls->session);
    } else {
        SSL_set_connect_state(tls->session);
    }
    return true;
}

void alr_tls_close(struct alr_tls *tls)
{
    assert(tls != NULL);
    SSL_free(tls->session);
    (void)BIO_free(tls->network); /* It returns 0 for NULL, which is not an error here. */
    tls->session = NULL;
    tls->network = NULL;
}

/* <result> comes from the last call to OpenSSL for this session. */
static enum alr_tls_status status_of(struct alr_tls *tls, int result)
{
    switch (SSL_get_error(tls->session, result)) {
    case SSL_ERROR_NONE:
        return ALR_TLS_OK;
    case SSL_ERROR_WANT_READ:
    case SSL_ERROR_WANT_WRITE:
        return ALR_TLS_WAIT;
    default:
        tls->failed = true;
        return ALR_TLS_FAILED;
    }
}

enum alr_tls_status alr_tls_handshake(struct alr_tls *tls)
{
    assert(tls != NULL);
    if (tls->failed) {
        return ALR_TLS_FAILED;
    }
    ERR_clear_error(); /* SSL_get_error needs an empty queue. */
    return status_of(tls, SSL_do_handshake(tls->session));
}

bool alr_tls_peer_id(const struct alr_tls *tls, uint8_t id[ALR_TLS_KEY_ID_BYTES])
{
    assert(tls != NULL);
    assert(id != NULL);
    return SSL_is_init_finished(tls->session) == 1 && key_id(SSL_get0_peer_certificate(tls->session), id);
}

bool alr_tls_is_login(const struct alr_tls *tls)
{
    assert(tls != NULL);
    const unsigned char *name = NULL;
    unsigned int size = 0;
    SSL_get0_alpn_selected(tls->session, &name, &size);
    return size == login_protocol[0] && memcmp(name, login_protocol + 1, size) == 0;
}

bool alr_tls_binding(const struct alr_tls *tls, uint8_t binding[ALR_TLS_BINDING_BYTES])
{
    assert(tls != NULL && binding != NULL);
    return SSL_is_init_finished(tls->session) == 1 &&
           SSL_export_keying_material(tls->session, binding, ALR_TLS_BINDING_BYTES, BINDING_LABEL,
                                      strlen(BINDING_LABEL), NULL, 0, 0) == 1;
}

enum alr_tls_status alr_tls_read(struct alr_tls *tls, uint8_t *data, size_t size, size_t *done)
{
    assert(tls != NULL);
    assert(data != NULL && size > 0);
    assert(done != NULL);

    *done = 0;
    if (tls->failed) {
        return ALR_TLS_FAILED;
    }
    ERR_clear_error();
    return status_of(tls, SSL_read_ex(tls->session, data, size, done));
}

enum alr_tls_status alr_tls_write(struct alr_tls *tls, const uint8_t *data, size_t size, size_t *done)
{
    assert(tls != NULL);
    assert(data != NULL && size > 0);
    assert(done != NULL);

    *done = 0;
    if (tls->failed) {
        return ALR_TLS_FAILED;
    }
    ERR_clear_error();
    return status_of(tls, SSL_write_ex(tls->session, data, size, done));
}

size_t alr_tls_put(struct alr_tls *tls, const uint8_t *data, size_t size)
{
    assert(tls != NULL);
    size_t done = 0;
    return size > 0 && BIO_write_ex(tls->network, data, size, &done) == 1 ? done : 0;
}

size_t alr_tls_take(struct alr_tls *tls, uint8_t *data, size_t size)
{
    assert(tls != NULL);
    size_t done = 0;
    return size > 0 && BIO_read_ex(tls->network, data, size, &done) == 1 ? done : 0;
}
