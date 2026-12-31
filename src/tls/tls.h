#ifndef ALR_TLS_TLS_H
#define ALR_TLS_TLS_H

/* The TLS connection between the Broker and the Target Tool.
 * It has no network code: the caller moves the encrypted bytes with alr_tls_put and alr_tls_take. */

#include <openssl/types.h>
#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#define ALR_TLS_KEY_ID_BYTES 32U
#define ALR_TLS_BINDING_BYTES 32U

enum alr_tls_role { ALR_TLS_TARGET, ALR_TLS_CONTROLLER };

enum alr_tls_status {
    ALR_TLS_OK,
    /* Move bytes in both directions, then make the same call again. */
    ALR_TLS_WAIT,
    /* The connection is over. alr_tls_take can still have a last message for the other side. */
    ALR_TLS_FAILED
};

/* The key pair of a Controller or a Target. */
struct alr_tls_identity {
    EVP_PKEY *key;
    X509 *certificate;
};

/* The settings that all connections of one program share. */
struct alr_tls_context {
    SSL_CTX *settings;
    enum alr_tls_role role;
};

struct alr_tls {
    SSL *session;
    BIO *network;
    bool failed;
};

/* Makes a new ML-DSA key pair. */
bool alr_tls_identity_create(struct alr_tls_identity *identity);
void alr_tls_identity_free(struct alr_tls_identity *identity);
/* The private key as PEM text with no passphrase. The caller must clear the text with alr_tls_clear.
 * Save returns the size, or 0 after an error. */
size_t alr_tls_identity_save(const struct alr_tls_identity *identity, uint8_t *pem, size_t size);
bool alr_tls_identity_load(struct alr_tls_identity *identity, const uint8_t *pem, size_t size);
void alr_tls_clear(void *data, size_t size);
/* The key ID is the SHA-256 hash of the public key. */
bool alr_tls_identity_id(const struct alr_tls_identity *identity, uint8_t id[ALR_TLS_KEY_ID_BYTES]);

/* The context keeps its own reference to the identity. */
bool alr_tls_context_open(struct alr_tls_context *context, enum alr_tls_role role,
                          const struct alr_tls_identity *identity);
void alr_tls_context_close(struct alr_tls_context *context);
/* Only for a Controller. All connections of this context ask for a login with the Tools Password and not
 * for a normal connection. */
bool alr_tls_context_login(struct alr_tls_context *context);

bool alr_tls_open(struct alr_tls *tls, const struct alr_tls_context *context);
void alr_tls_close(struct alr_tls *tls);

/* OK means that the other side has the private key of its key ID. It does not mean that the key is
 * known. The caller must compare alr_tls_peer_id with the keys that it trusts. */
enum alr_tls_status alr_tls_handshake(struct alr_tls *tls);
bool alr_tls_peer_id(const struct alr_tls *tls, uint8_t id[ALR_TLS_KEY_ID_BYTES]);
/* True if both sides agreed on a login. Call it after the handshake. */
bool alr_tls_is_login(const struct alr_tls *tls);
/* A value that only the two sides of this connection have (tls-exporter, RFC 9266). Each connection has
 * another one. Call it after the handshake. */
bool alr_tls_binding(const struct alr_tls *tls, uint8_t binding[ALR_TLS_BINDING_BYTES]);

/* Plain bytes. <done> can be less than <size>. <size> must not be 0.
 * After WAIT, the next write must start with the same bytes, but their address can be different. */
enum alr_tls_status alr_tls_read(struct alr_tls *tls, uint8_t *data, size_t size, size_t *done);
enum alr_tls_status alr_tls_write(struct alr_tls *tls, const uint8_t *data, size_t size, size_t *done);

/* Encrypted bytes from and to the network. Both return the number of bytes that they moved.
 * 0 means that the buffer is full (put) or empty (take). */
size_t alr_tls_put(struct alr_tls *tls, const uint8_t *data, size_t size);
size_t alr_tls_take(struct alr_tls *tls, uint8_t *data, size_t size);

#endif
