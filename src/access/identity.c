#include "access/identity.h"

#include <assert.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "common/bytes.h"
#include "common/limits.h"
#include "common/program.h"
#include "platform/files.h"

enum { HEX_CHARS = 2 * ALR_TLS_KEY_ID_BYTES };

_Static_assert(HEX_CHARS + 1 == ALR_KEY_TEXT_BYTES, "The text of a key ID has another size.");

void alr_key_text(const uint8_t id[ALR_TLS_KEY_ID_BYTES], char text[ALR_KEY_TEXT_BYTES])
{
    static const char digits[] = "0123456789abcdef";
    for (size_t i = 0; i < ALR_TLS_KEY_ID_BYTES; i++) {
        const uint32_t byte = id[i];
        text[2 * i] = digits[byte >> 4U];
        text[(2 * i) + 1] = digits[byte & 0x0FU];
    }
    text[HEX_CHARS] = '\0';
}

static bool create(const char *path, struct alr_tls_identity *identity)
{
    static uint8_t pem[ALR_MAX_KEY_FILE_BYTES];
    if (!alr_tls_identity_create(identity)) {
        return false;
    }
    const size_t size = alr_tls_identity_save(identity, pem, sizeof pem);
    const bool saved = size > 0 && alr_file_write(path, pem, size);
    alr_tls_clear(pem, sizeof pem);
    if (!saved) {
        alr_tls_identity_free(identity);
    }
    return saved;
}

static bool load_or_create(const char *path, struct alr_tls_identity *identity)
{
    static uint8_t pem[ALR_MAX_KEY_FILE_BYTES];
    size_t size = 0;
    const enum alr_file_status status = alr_file_read(path, pem, sizeof pem, &size);
    if (status == ALR_FILE_MISSING) {
        return create(path, identity);
    }
    const bool loaded = status == ALR_FILE_OK && alr_tls_identity_load(identity, pem, size);
    alr_tls_clear(pem, sizeof pem);
    return loaded;
}

bool alr_identity_open(const char *folder, struct alr_tls_identity *identity)
{
    assert(folder != NULL && identity != NULL);
    char path[ALR_MAX_PATH_BYTES];
    char lock_path[ALR_MAX_PATH_BYTES];
    struct alr_lock lock;
    /* Two programs that start at the same time must not make two keys. */
    if (!alr_folder_create(folder) || !alr_path_join(folder, "identity.pem", path, sizeof path) ||
        !alr_path_join(folder, "identity.lock", lock_path, sizeof lock_path) ||
        !alr_file_lock(lock_path, ALR_BROKER_START_MS, &lock)) {
        return false;
    }
    const bool open = load_or_create(path, identity);
    alr_file_unlock(&lock);
    return open;
}

bool alr_trusted(const char *folder, const char *list, const uint8_t id[ALR_TLS_KEY_ID_BYTES])
{
    static uint8_t text[ALR_MAX_TRUST_FILE_BYTES];
    char path[ALR_MAX_PATH_BYTES];
    char hex[HEX_CHARS + 1];
    size_t size = 0;
    alr_key_text(id, hex);
    if (!alr_path_join(folder, list, path, sizeof path) ||
        alr_file_read(path, text, sizeof text, &size) != ALR_FILE_OK) {
        return false;
    }
    size_t start = 0;
    while (start < size) {
        const uint8_t *end = memchr(text + start, '\n', size - start);
        const size_t length = end == NULL ? size - start : (size_t)(end - (text + start));
        if (length == HEX_CHARS && memcmp(text + start, hex, HEX_CHARS) == 0) {
            return true;
        }
        start += length + 1;
    }
    return false;
}

static bool add_line(const char *path, const uint8_t id[ALR_TLS_KEY_ID_BYTES])
{
    static uint8_t text[ALR_MAX_TRUST_FILE_BYTES];
    char hex[HEX_CHARS + 1];
    size_t size = 0;
    const enum alr_file_status status = alr_file_read(path, text, sizeof text, &size);
    /* The last line of a file that a person wrote can have no end. */
    if (status == ALR_FILE_FAILED || sizeof text - size < HEX_CHARS + 2) {
        return false;
    }
    if (size > 0 && text[size - 1] != '\n') {
        text[size] = '\n';
        size++;
    }
    alr_key_text(id, hex);
    alr_copy(text + size, hex, HEX_CHARS);
    text[size + HEX_CHARS] = '\n';
    return alr_file_write(path, text, size + HEX_CHARS + 1);
}

bool alr_trust(const char *folder, const char *list, const uint8_t id[ALR_TLS_KEY_ID_BYTES])
{
    assert(folder != NULL && list != NULL && id != NULL);
    char path[ALR_MAX_PATH_BYTES];
    char lock_path[ALR_MAX_PATH_BYTES];
    struct alr_lock lock;
    if (!alr_path_join(folder, list, path, sizeof path) ||
        !alr_path_join(folder, "trust.lock", lock_path, sizeof lock_path) ||
        !alr_file_lock(lock_path, ALR_TRUST_LOCK_MS, &lock)) {
        return false;
    }
    const bool trusted = alr_trusted(folder, list, id) || add_line(path, id);
    alr_file_unlock(&lock);
    return trusted;
}

int alr_identity_print(const char *folder)
{
    struct alr_tls_identity identity;
    uint8_t id[ALR_TLS_KEY_ID_BYTES];
    char hex[HEX_CHARS + 1];
    if (!alr_identity_open(folder, &identity)) {
        /* The exit code reports the error, also when stderr is closed. */
        (void)fprintf(stderr, "error: The key file in %s cannot be used.\n", folder);
        return ALR_EXIT_ERROR; /* The exit code reports the error, also when stderr is closed. */
    }
    const bool known = alr_tls_identity_id(&identity, id);
    alr_tls_identity_free(&identity);
    if (!known) {
        return ALR_EXIT_ERROR;
    }
    alr_key_text(id, hex);
    return printf("%s\n", hex) > 0 && fflush(stdout) == 0 ? EXIT_SUCCESS : ALR_EXIT_ERROR;
}
