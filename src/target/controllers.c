#include "target/controllers.h"

#include <assert.h>
#include <stdbool.h>
#include <stdio.h>
#include <string.h>

#include "access/identity.h"
#include "access/trust_list.h"
#include "common/bytes.h"
#include "platform/files.h"

enum { HEX_CHARS = 2 * ALR_TLS_KEY_ID_BYTES, LINE_BYTES = HEX_CHARS + (2 * ALR_TIME_BYTES) + ALR_MAX_ADDRESS_BYTES + 8 };

struct entry {
    bool used;
    struct alr_controller_details details;
};

static struct entry entries[ALR_MAX_CONTROLLER_DETAILS];
static uint8_t text[ALR_MAX_TRUST_FILE_BYTES];
static const char *state_folder;

static struct entry *find(const uint8_t id[ALR_TLS_KEY_ID_BYTES])
{
    for (size_t i = 0; i < ALR_MAX_CONTROLLER_DETAILS; i++) {
        if (entries[i].used && memcmp(entries[i].details.id, id, ALR_TLS_KEY_ID_BYTES) == 0) {
            return &entries[i];
        }
    }
    return NULL;
}

/* A place that is free, or the place of a Controller with no access. NULL: there is none. */
static struct entry *free_place(void)
{
    for (size_t i = 0; i < ALR_MAX_CONTROLLER_DETAILS; i++) {
        if (!entries[i].used) {
            return &entries[i];
        }
    }
    for (size_t i = 0; i < ALR_MAX_CONTROLLER_DETAILS; i++) {
        if (!alr_trusted(state_folder, ALR_TRUSTED_CONTROLLERS, entries[i].details.id)) {
            return &entries[i];
        }
    }
    return NULL;
}

/* Finds the entry, or makes an empty one. */
static struct entry *open_entry(const uint8_t id[ALR_TLS_KEY_ID_BYTES])
{
    struct entry *entry = find(id);
    if (entry == NULL) {
        entry = free_place();
        if (entry != NULL) {
            *entry = (struct entry){.used = true};
            alr_copy(entry->details.id, id, ALR_TLS_KEY_ID_BYTES);
        }
    }
    return entry;
}

static const char *or_mark(const char *value)
{
    return value[0] == '\0' ? "-" : value;
}

static size_t write_line(const struct alr_controller_details *details, char *line)
{
    static const char digits[] = "0123456789abcdef";
    for (size_t i = 0; i < ALR_TLS_KEY_ID_BYTES; i++) {
        const uint32_t byte = details->id[i];
        line[2 * i] = digits[byte >> 4U];
        line[(2 * i) + 1] = digits[byte & 0x0FU];
    }
    const int length = snprintf(line + HEX_CHARS, LINE_BYTES - HEX_CHARS, "\t%s\t%s\t%s\n", or_mark(details->added),
                                or_mark(details->connected), or_mark(details->name));
    assert(length > 0 && (size_t)length < LINE_BYTES - HEX_CHARS); /* Each value has a limit. */
    return HEX_CHARS + (size_t)length;
}

static void save(void)
{
    char path[ALR_MAX_PATH_BYTES];
    size_t used = 0;
    _Static_assert(ALR_MAX_TRUST_FILE_BYTES >= ALR_MAX_CONTROLLER_DETAILS * LINE_BYTES, "The file is too small.");
    for (size_t i = 0; i < ALR_MAX_CONTROLLER_DETAILS; i++) {
        if (entries[i].used) {
            used += write_line(&entries[i].details, (char *)text + used);
        }
    }
    if (!alr_path_join(state_folder, "controllers", path, sizeof path) || !alr_file_write(path, text, used)) {
        (void)fprintf(stderr, "error: The names and dates of the Controllers cannot be saved.\n"); /* Only for the log. */
    }
}

/* Takes the text up to <end> and moves <at> after it. */
static bool take(const uint8_t **at, const uint8_t *stop, uint8_t end, char *value, size_t size)
{
    const uint8_t *found = memchr(*at, end, (size_t)(stop - *at));
    if (found == NULL || (size_t)(found - *at) >= size) {
        return false;
    }
    const size_t length = (size_t)(found - *at);
    alr_copy(value, *at, length);
    value[length] = '\0';
    if (strcmp(value, "-") == 0) {
        value[0] = '\0';
    }
    *at = found + 1;
    return true;
}

static void load_line(const uint8_t *at, const uint8_t *stop)
{
    char hex[HEX_CHARS + 1];
    struct alr_key_id key;
    struct alr_controller_details details = {0};
    if (!take(&at, stop, '\t', hex, sizeof hex) || !alr_key_id_read(hex, strlen(hex), &key) ||
        !take(&at, stop, '\t', details.added, sizeof details.added) ||
        !take(&at, stop, '\t', details.connected, sizeof details.connected) ||
        !take(&at, stop, '\n', details.name, sizeof details.name)) {
        return; /* Only this information is lost. */
    }
    struct entry *entry = open_entry(key.bytes);
    if (entry != NULL) {
        alr_copy(details.id, key.bytes, sizeof details.id);
        entry->details = details;
    }
}

void alr_controllers_start(const char *folder)
{
    assert(folder != NULL);
    char path[ALR_MAX_PATH_BYTES];
    size_t size = 0;
    state_folder = folder;
    if (!alr_path_join(folder, "controllers", path, sizeof path) ||
        alr_file_read(path, text, sizeof text, &size) != ALR_FILE_OK) {
        return;
    }
    const uint8_t *at = text;
    const uint8_t *stop = text + size;
    while (at < stop) {
        const uint8_t *end = memchr(at, '\n', (size_t)(stop - at));
        if (end == NULL) {
            break;
        }
        load_line(at, end + 1);
        at = end + 1;
    }
}

const struct alr_controller_details *alr_controllers_find(const uint8_t id[ALR_TLS_KEY_ID_BYTES])
{
    const struct entry *entry = find(id);
    return entry == NULL ? NULL : &entry->details;
}

static void set_time(char value[ALR_TIME_BYTES])
{
    if (!alr_record_time(value, ALR_TIME_BYTES)) {
        value[0] = '\0';
    }
}

void alr_controllers_added(const uint8_t id[ALR_TLS_KEY_ID_BYTES])
{
    struct entry *entry = open_entry(id);
    if (entry != NULL) {
        set_time(entry->details.added);
        save();
    }
}

void alr_controllers_connected(const uint8_t id[ALR_TLS_KEY_ID_BYTES])
{
    struct entry *entry = open_entry(id);
    if (entry != NULL) {
        set_time(entry->details.connected);
        save();
    }
}

void alr_controllers_named(const uint8_t id[ALR_TLS_KEY_ID_BYTES], const uint8_t *name, size_t size)
{
    assert(name != NULL);
    char value[ALR_MAX_ADDRESS_BYTES];
    const size_t length = size < sizeof value ? size : sizeof value - 1;
    for (size_t i = 0; i < length; i++) {
        value[i] = (char)(name[i] < ' ' || name[i] == 0x7FU ? '?' : name[i]);
    }
    value[length] = '\0';
    struct entry *entry = open_entry(id);
    if (entry != NULL && strcmp(entry->details.name, value) != 0) {
        alr_copy(entry->details.name, value, length + 1);
        save();
    }
}

void alr_controllers_forget(const uint8_t id[ALR_TLS_KEY_ID_BYTES])
{
    struct entry *entry = find(id);
    if (entry != NULL) {
        entry->used = false;
        save();
    }
}
