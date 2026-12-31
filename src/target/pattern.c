#include "target/pattern.h"

#include <string.h>

#include "common/bytes.h"
#include "platform/folder.h"
#include "target/text.h"

/* A brace group in a text: "{", then the first comma or the end, then "}". */
struct group {
    size_t open;
    size_t close;
};

/* Finds a group with no other group in it. */
static bool find_group(const char *text, struct group *group)
{
    bool opened = false;
    for (size_t i = 0; text[i] != '\0'; i++) {
        if (text[i] == '{') {
            group->open = i;
            opened = true;
        } else if (text[i] == '}' && opened) {
            group->close = i;
            return true;
        }
    }
    return false;
}

/* Writes <text> with one choice in the place of the group. The result is always shorter than <text>. */
static void choose(const char *text, const struct group *group, size_t start, size_t end, char *result)
{
    const size_t choice = end - start;
    alr_copy(result, text, group->open);
    alr_copy(result + group->open, text + start, choice);
    alr_copy(result + group->open + choice, text + group->close + 1, strlen(text + group->close + 1) + 1);
}

/* Replaces one text with all choices of one group. */
static bool expand(struct alr_pattern *pattern, size_t index, const struct group *group)
{
    char text[ALR_MAX_PATTERN_BYTES];
    size_t start = group->open + 1;
    size_t target = index;
    alr_copy(text, pattern->texts[index], sizeof text);
    for (size_t i = start; i <= group->close; i++) {
        if (text[i] != ',' && i != group->close) {
            continue;
        }
        if (target == ALR_MAX_PATTERNS) {
            return false;
        }
        choose(text, group, start, i, pattern->texts[target]);
        start = i + 1;
        target = pattern->count;
        pattern->count += i == group->close ? 0 : 1;
    }
    return true;
}

const char *alr_pattern_parse(struct alr_pattern *pattern, const uint8_t *data, size_t size)
{
    if (size == 0 || size >= ALR_MAX_PATTERN_BYTES || memchr(data, '\0', size) != NULL) {
        return "The pattern is empty or too long.";
    }
    char *text = pattern->texts[0];
    alr_copy(text, data, size);
    text[size] = '\0';
    for (size_t i = 0; i < size && alr_folder_windows_names(); i++) {
        if (text[i] == '\\') {
            text[i] = '/';
        }
    }
    if (text[0] == '/' || strchr(text, ':') != NULL) {
        return "The pattern must start at the folder, for example src/**/*.c, and not with a full path.";
    }
    pattern->count = 1;
    /* Each pass removes one pair of braces from one text, so the loop ends. */
    for (size_t i = 0; i < pattern->count; i++) {
        struct group group;
        while (find_group(pattern->texts[i], &group)) {
            if (!expand(pattern, i, &group)) {
                return "The braces of the pattern have too many choices.";
            }
        }
    }
    return NULL;
}

/* Reads one character. A byte that is not UTF-8 is a character too. */
static size_t next_character(const char *text, uint32_t *code)
{
    const uint8_t *data = (const uint8_t *)text;
    size_t length = 0;
    while (length < 4 && data[length] != 0) {
        length++;
    }
    const size_t size = alr_utf8_read(data, length, code);
    if (size == 0) {
        *code = data[0];
        return 1;
    }
    return size;
}

static uint32_t fold(uint32_t code)
{
    return alr_folder_windows_names() && code >= 'A' && code <= 'Z' ? code + ('a' - 'A') : code;
}

/* Compares a character with the set after "[". <end> is the position after "]", or 0 if the set has no end. Then
 * "[" is a normal character. */
static bool in_set(const char *set, uint32_t code, size_t *end)
{
    const bool negative = set[0] == '!' || set[0] == '^';
    size_t i = negative ? 1 : 0;
    const size_t start = i;
    bool found = false;
    *end = 0;
    while (set[i] != '\0' && (set[i] != ']' || i == start)) {
        uint32_t first = 0;
        i += next_character(set + i, &first);
        uint32_t last = first;
        if (set[i] == '-' && set[i + 1] != '\0' && set[i + 1] != ']') {
            i++;
            i += next_character(set + i, &last);
        }
        found = found || (code >= first && code <= last) || (fold(code) >= fold(first) && fold(code) <= fold(last));
    }
    if (set[i] == ']') {
        *end = i + 1;
    }
    return found != negative;
}

/* Compares one character of the path with one element of the pattern. Returns the size of the element, or 0. */
static size_t matches_one(const char *pattern, uint32_t code)
{
    uint32_t wanted = 0;
    if (pattern[0] == '\0') {
        return 0;
    }
    if (pattern[0] == '?') {
        return code == '/' ? 0 : 1;
    }
    if (pattern[0] == '[') {
        size_t end = 0;
        const bool found = in_set(pattern + 1, code, &end);
        if (end > 0) {
            return found && code != '/' ? end + 1 : 0;
        }
    }
    const size_t size = next_character(pattern, &wanted);
    return fold(wanted) == fold(code) ? size : 0;
}

/* A place to continue after a wrong guess. Only the last one of each kind is necessary: a later "*" can match
 * everything that an earlier one leaves. */
struct guess {
    const char *pattern; /* After the star. NULL: no star. */
    const char *path;    /* The next try. */
};

/* Goes back to the last star, which then takes one character or one folder more. */
static bool try_again(struct guess *name, struct guess *folders, const char **pattern, const char **path)
{
    if (name->pattern != NULL && *name->path != '\0' && *name->path != '/') {
        name->path++;
        *pattern = name->pattern;
        *path = name->path;
        return true;
    }
    if (folders->pattern == NULL) {
        return false;
    }
    const char *slash = strchr(folders->path, '/');
    if (slash == NULL) {
        return false;
    }
    folders->path = slash + 1;
    name->pattern = NULL;
    *pattern = folders->pattern;
    *path = folders->path;
    return true;
}

static bool matches(const char *pattern, const char *path)
{
    struct guess name = {0};
    struct guess folders = {0};
    bool part_starts = true; /* The start of a part between "/". */
    while (*pattern != '\0' || *path != '\0') {
        if (part_starts && strcmp(pattern, "**") == 0) {
            return true;
        }
        if (part_starts && strncmp(pattern, "**/", 3) == 0) {
            pattern += 3;
            folders = (struct guess){.pattern = pattern, .path = path};
            name.pattern = NULL;
            continue;
        }
        part_starts = false;
        if (*pattern == '*') {
            pattern++;
            name = (struct guess){.pattern = pattern, .path = path};
            continue;
        }
        uint32_t code = 0;
        const size_t size = *path == '\0' ? 0 : next_character(path, &code);
        const size_t used = size == 0 ? 0 : matches_one(pattern, code);
        if (used > 0) {
            pattern += used;
            path += size;
            part_starts = code == '/';
        } else if (!try_again(&name, &folders, &pattern, &path)) {
            return false;
        } else {
            part_starts = name.pattern == NULL;
        }
    }
    return true;
}

bool alr_pattern_matches(const struct alr_pattern *pattern, const char *path)
{
    const char *slash = strrchr(path, '/');
    const char *name = slash == NULL ? path : slash + 1;
    for (size_t i = 0; i < pattern->count; i++) {
        const char *text = pattern->texts[i];
        if (matches(text, strchr(text, '/') == NULL ? name : path)) {
            return true;
        }
    }
    return false;
}
