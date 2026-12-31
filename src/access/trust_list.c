#include "access/trust_list.h"

#include <assert.h>
#include <string.h>

#include "common/bytes.h"
#include "platform/files.h"

enum { HEX_CHARS = 2 * ALR_TLS_KEY_ID_BYTES };

_Static_assert(ALR_MAX_TRUSTED_KEYS > ALR_MAX_TRUST_FILE_BYTES / (HEX_CHARS + 1), "A full file must fit.");

static uint8_t text[ALR_MAX_TRUST_FILE_BYTES];

static bool read_digit(char c, uint32_t *value)
{
    if (c >= '0' && c <= '9') {
        *value = (uint32_t)(c - '0');
        return true;
    }
    if (c >= 'a' && c <= 'f') {
        *value = (uint32_t)(c - 'a') + 10U;
        return true;
    }
    return false;
}

bool alr_key_id_read(const char *hex, size_t size, struct alr_key_id *key)
{
    assert(hex != NULL && key != NULL);
    if (size != HEX_CHARS) {
        return false;
    }
    for (size_t i = 0; i < ALR_TLS_KEY_ID_BYTES; i++) {
        uint32_t high = 0;
        uint32_t low = 0;
        if (!read_digit(hex[2 * i], &high) || !read_digit(hex[(2 * i) + 1], &low)) {
            return false;
        }
        key->bytes[i] = (uint8_t)((high << 4U) | low);
    }
    return true;
}

/* The size of the line at <start>, with its line end. */
static size_t line_size(size_t start, size_t size)
{
    const uint8_t *end = memchr(text + start, '\n', size - start);
    return end == NULL ? size - start : (size_t)(end + 1 - (text + start));
}

static bool read_line(size_t start, size_t length, struct alr_key_id *key)
{
    const size_t content = length > 0 && text[start + length - 1] == '\n' ? length - 1 : length;
    return alr_key_id_read((const char *)text + start, content, key);
}

static bool contains(const struct alr_key_id *keys, size_t count, const struct alr_key_id *key)
{
    for (size_t i = 0; i < count; i++) {
        if (memcmp(keys[i].bytes, key->bytes, sizeof key->bytes) == 0) {
            return true;
        }
    }
    return false;
}

bool alr_trust_list(const char *folder, const char *list, struct alr_key_id keys[ALR_MAX_TRUSTED_KEYS],
                    size_t *count)
{
    assert(folder != NULL && list != NULL && keys != NULL && count != NULL);
    char path[ALR_MAX_PATH_BYTES];
    size_t size = 0;
    *count = 0;
    if (!alr_path_join(folder, list, path, sizeof path)) {
        return false;
    }
    const enum alr_file_status status = alr_file_read(path, text, sizeof text, &size);
    if (status != ALR_FILE_OK) {
        return status == ALR_FILE_MISSING;
    }
    size_t start = 0;
    while (start < size && *count < ALR_MAX_TRUSTED_KEYS) {
        const size_t length = line_size(start, size);
        if (read_line(start, length, &keys[*count]) && !contains(keys, *count, &keys[*count])) {
            (*count)++;
        }
        start += length;
    }
    return true;
}

static bool remove_lines(const char *path, const uint8_t id[ALR_TLS_KEY_ID_BYTES])
{
    size_t size = 0;
    const enum alr_file_status status = alr_file_read(path, text, sizeof text, &size);
    if (status != ALR_FILE_OK) {
        return status == ALR_FILE_MISSING;
    }
    size_t start = 0;
    size_t kept = 0;
    while (start < size) {
        struct alr_key_id key;
        const size_t length = line_size(start, size);
        if (!read_line(start, length, &key) || memcmp(key.bytes, id, sizeof key.bytes) != 0) {
            alr_move(text + kept, text + start, length);
            kept += length;
        }
        start += length;
    }
    return kept == size || alr_file_write(path, text, kept);
}

bool alr_untrust(const char *folder, const char *list, const uint8_t id[ALR_TLS_KEY_ID_BYTES])
{
    assert(folder != NULL && list != NULL && id != NULL);
    char path[ALR_MAX_PATH_BYTES];
    char lock_path[ALR_MAX_PATH_BYTES];
    struct alr_lock lock;
    /* The same lock as alr_trust. */
    if (!alr_path_join(folder, list, path, sizeof path) ||
        !alr_path_join(folder, "trust.lock", lock_path, sizeof lock_path) ||
        !alr_file_lock(lock_path, ALR_TRUST_LOCK_MS, &lock)) {
        return false;
    }
    const bool removed = remove_lines(path, id);
    alr_file_unlock(&lock);
    return removed;
}
