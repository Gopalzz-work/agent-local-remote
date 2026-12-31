#include "common/known_targets.h"

#include <assert.h>
#include <stdint.h>
#include <stdio.h>
#include <string.h>

#include "common/bytes.h"
#include "platform/files.h"

struct line {
    bool name; /* False: an address. */
    char key[ALR_KEY_TEXT_BYTES];
    char value[ALR_ADDRESS_TEXT_BYTES];
};

static const char address_word[] = "address ";
static const char name_word[] = "name ";

/* The content of the file. Each public function loads it first. */
static struct line lines[ALR_MAX_KNOWN_LINES];
static size_t count;
static char file_text[ALR_MAX_KNOWN_FILE_BYTES];

static bool letter(char c)
{
    return (c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z');
}

static bool digit(char c)
{
    return c >= '0' && c <= '9';
}

bool alr_name_valid(const char *text, size_t size)
{
    if (size == 0 || size > ALR_MAX_NAME_CHARS || !letter(text[0])) {
        return false;
    }
    for (size_t i = 1; i < size; i++) {
        if (!letter(text[i]) && !digit(text[i]) && text[i] != '.' && text[i] != '-' && text[i] != '_') {
            return false;
        }
    }
    return true;
}

static char lower(char c)
{
    if (c >= 'A' && c <= 'Z') {
        return (char)(c - 'A' + 'a');
    }
    return c;
}

/* Upper and lower case are the same in a name. */
static bool same_name(const char *a, const char *b)
{
    size_t i = 0;
    while (a[i] != '\0' && lower(a[i]) == lower(b[i])) {
        i++;
    }
    return lower(a[i]) == lower(b[i]);
}

static bool key_valid(const char *text)
{
    for (size_t i = 0; i < ALR_KEY_TEXT_BYTES - 1; i++) {
        if (!digit(text[i]) && (text[i] < 'a' || text[i] > 'f')) {
            return false;
        }
    }
    return true;
}

/* <text> has no line end. */
static bool read_line(const char *text, size_t size, struct line *line)
{
    const size_t key_chars = ALR_KEY_TEXT_BYTES - 1;
    line->name = size >= sizeof name_word - 1 && memcmp(text, name_word, sizeof name_word - 1) == 0;
    const char *word = line->name ? name_word : address_word;
    const size_t word_size = strlen(word);
    if (size <= word_size + key_chars + 1 || memcmp(text, word, word_size) != 0) {
        return false;
    }
    const char *key = text + word_size;
    const char *value = key + key_chars + 1;
    const size_t value_size = size - word_size - key_chars - 1;
    if (!key_valid(key) || key[key_chars] != ' ' || value_size >= sizeof line->value ||
        memchr(value, '\0', value_size) != NULL || (line->name && !alr_name_valid(value, value_size))) {
        return false;
    }
    alr_copy(line->key, key, key_chars);
    line->key[key_chars] = '\0';
    alr_copy(line->value, value, value_size);
    line->value[value_size] = '\0';
    return true;
}

/* A missing file is an empty list. An error is never an empty list, because then a different PC could use a
 * known address. */
static bool load(const char *folder)
{
    char path[ALR_MAX_PATH_BYTES];
    size_t size = 0;
    count = 0;
    if (!alr_path_join(folder, ALR_KNOWN_TARGETS, path, sizeof path)) {
        return false;
    }
    const enum alr_file_status status = alr_file_read(path, (uint8_t *)file_text, sizeof file_text, &size);
    if (status != ALR_FILE_OK) {
        return status == ALR_FILE_MISSING;
    }
    size_t start = 0;
    while (start < size) {
        const char *end = memchr(file_text + start, '\n', size - start);
        if (end == NULL || count == ALR_MAX_KNOWN_LINES) {
            return false;
        }
        const size_t length = (size_t)(end - (file_text + start));
        if (!read_line(file_text + start, length, &lines[count])) {
            return false;
        }
        count++;
        start += length + 1;
    }
    return true;
}

static bool save(const char *folder)
{
    char path[ALR_MAX_PATH_BYTES];
    size_t used = 0;
    for (size_t i = 0; i < count; i++) {
        const int length = snprintf(file_text + used, sizeof file_text - used, "%s%s %s\n",
                                    lines[i].name ? name_word : address_word, lines[i].key, lines[i].value);
        if (length <= 0 || (size_t)length >= sizeof file_text - used) {
            return false;
        }
        used += (size_t)length;
    }
    return alr_path_join(folder, ALR_KNOWN_TARGETS, path, sizeof path) &&
           alr_file_write(path, (const uint8_t *)file_text, used);
}

static bool lock_list(const char *folder, struct alr_lock *lock)
{
    char path[ALR_MAX_PATH_BYTES];
    return alr_path_join(folder, "trust.lock", path, sizeof path) &&
           alr_file_lock(path, ALR_TRUST_LOCK_MS, lock);
}

/* The last line of this kind for a key. NULL if there is none. */
static const struct line *line_of_key(const char *key, bool name)
{
    const struct line *found = NULL;
    for (size_t i = 0; i < count; i++) {
        if (lines[i].name == name && strcmp(lines[i].key, key) == 0) {
            found = &lines[i];
        }
    }
    return found;
}

static const struct line *line_of_value(const char *value, bool name)
{
    for (size_t i = 0; i < count; i++) {
        if (lines[i].name == name &&
            (name ? same_name(lines[i].value, value) : strcmp(lines[i].value, value) == 0)) {
            return &lines[i];
        }
    }
    return NULL;
}

static void remove_line(const struct line *line)
{
    const size_t index = (size_t)(line - lines);
    assert(index < count);
    alr_move(&lines[index], &lines[index + 1], (count - index - 1) * sizeof lines[0]);
    count--;
}

/* If the list is full, the oldest address goes that is not the newest one of its Target. */
static bool add_line(const char *key, bool name, const char *value)
{
    for (size_t i = 0; count == ALR_MAX_KNOWN_LINES && i < count; i++) {
        if (!lines[i].name && line_of_key(lines[i].key, false) != &lines[i]) {
            remove_line(&lines[i]);
        }
    }
    if (count == ALR_MAX_KNOWN_LINES) {
        return false;
    }
    struct line *line = &lines[count];
    line->name = name;
    /* The callers checked that the texts fit. */
    (void)snprintf(line->key, sizeof line->key, "%s", key);
    (void)snprintf(line->value, sizeof line->value, "%s", value);
    count++;
    return true;
}

static void describe(const char *key, struct alr_known_target *known)
{
    const struct line *name = line_of_key(key, true);
    const struct line *address = line_of_key(key, false);
    /* The texts always fit: read_line checked them. */
    (void)snprintf(known->key, sizeof known->key, "%s", key);
    (void)snprintf(known->name, sizeof known->name, "%.*s", (int)ALR_MAX_NAME_CHARS,
                   name == NULL ? "" : name->value);
    (void)snprintf(known->address, sizeof known->address, "%s", address == NULL ? "" : address->value);
}

static const char *find_name(const char *folder, const char *text, size_t size, struct alr_address *address,
                             struct alr_known_target *known)
{
    char name[ALR_MAX_NAME_CHARS + 1];
    alr_copy(name, text, size);
    name[size] = '\0';
    if (!load(folder)) {
        return ALR_KNOWN_ERROR;
    }
    const struct line *line = line_of_value(name, true);
    if (line == NULL) {
        return "No Target has this name. Use alr targets to see the names.";
    }
    describe(line->key, known);
    if (known->address[0] != '\0' && !alr_address_parse(known->address, strlen(known->address), address)) {
        return ALR_KNOWN_ERROR;
    }
    return NULL;
}

const char *alr_known_find(const char *folder, const char *text, size_t size, struct alr_address *address,
                           struct alr_known_target *known)
{
    assert(folder != NULL && text != NULL && address != NULL && known != NULL);
    char standard[ALR_ADDRESS_TEXT_BYTES];
    *address = (struct alr_address){.port = 0};
    *known = (struct alr_known_target){.key = ""};
    if (alr_name_valid(text, size)) {
        return find_name(folder, text, size, address, known);
    }
    if (!alr_address_parse(text, size, address)) {
        return "The Target is not a correct IP address.";
    }
    if (!load(folder)) {
        return ALR_KNOWN_ERROR;
    }
    alr_address_text(address, standard);
    const struct line *line = line_of_value(standard, false);
    if (line != NULL) {
        describe(line->key, known);
    }
    return NULL;
}

const char *alr_known_resolve(const char *folder, const char *text, size_t size, struct alr_address *address,
                              struct alr_known_target *known)
{
    const char *problem = alr_known_find(folder, text, size, address, known);
    if (problem == NULL && address->host[0] == '\0') {
        return "The address of this Target is not known now. Use its new IP address.";
    }
    return problem;
}

static bool seen(const char *folder, const char *key, const char *address, bool replace)
{
    if (!load(folder)) {
        return false;
    }
    const struct line *line = line_of_value(address, false);
    if (line != NULL) {
        const bool same = strcmp(line->key, key) == 0;
        if (!same && !replace) {
            return false;
        }
        if (same && line_of_key(key, false) == line) {
            return true; /* It is the newest one already. */
        }
        remove_line(line);
    }
    return add_line(key, false, address) && save(folder);
}

bool alr_known_seen(const char *folder, const char *key, const struct alr_address *address, bool replace)
{
    assert(folder != NULL && key != NULL && address != NULL);
    char text[ALR_ADDRESS_TEXT_BYTES];
    struct alr_lock lock;
    alr_address_text(address, text);
    if (!lock_list(folder, &lock)) {
        return false;
    }
    const bool saved = seen(folder, key, text, replace);
    alr_file_unlock(&lock);
    return saved;
}

static const char *set_name(const char *folder, const char *key, const char *name)
{
    if (!load(folder)) {
        return ALR_KNOWN_ERROR;
    }
    const struct line *owner = line_of_value(name, true);
    if (owner != NULL && strcmp(owner->key, key) != 0) {
        if (line_of_key(owner->key, false) != NULL) {
            return "Another Target has this name. Give that Target a new name first.";
        }
        remove_line(owner);
    }
    const struct line *old = line_of_key(key, true);
    if (old != NULL) {
        remove_line(old);
    }
    return add_line(key, true, name) && save(folder) ? NULL : "The name cannot be saved.";
}

const char *alr_known_set_name(const char *folder, const char *key, const char *name)
{
    assert(folder != NULL && key != NULL && alr_name_valid(name, strlen(name)));
    struct alr_lock lock;
    if (!lock_list(folder, &lock)) {
        return ALR_KNOWN_ERROR;
    }
    const char *problem = set_name(folder, key, name);
    alr_file_unlock(&lock);
    return problem;
}

static bool forget(const char *folder, const char *key)
{
    if (!load(folder)) {
        return false;
    }
    size_t kept = 0;
    for (size_t i = 0; i < count; i++) {
        if (strcmp(lines[i].key, key) != 0) {
            lines[kept] = lines[i];
            kept++;
        }
    }
    const bool changed = kept != count;
    count = kept;
    return !changed || save(folder);
}

bool alr_known_forget(const char *folder, const char *key)
{
    assert(folder != NULL && key != NULL);
    struct alr_lock lock;
    if (!lock_list(folder, &lock)) {
        return false;
    }
    const bool removed = forget(folder, key);
    alr_file_unlock(&lock);
    return removed;
}

bool alr_known_list(const char *folder, struct alr_known_target targets[ALR_MAX_KNOWN_LINES], size_t *found)
{
    *found = 0;
    if (!load(folder)) {
        return false;
    }
    for (size_t i = 0; i < count; i++) {
        /* The last address of a key stands for its Target. A key with only a name has no address now. */
        const struct line *address = line_of_key(lines[i].key, false);
        if (address == &lines[i] || (address == NULL && lines[i].name)) {
            describe(lines[i].key, &targets[*found]);
            (*found)++;
        }
    }
    return true;
}
