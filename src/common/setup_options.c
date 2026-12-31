#include "common/setup_options.h"

#include <assert.h>
#include <string.h>

#include "common/limits.h"
#include "common/program.h"

enum { MAX_PORT = 65535 };

#define NAME_CHARACTERS "abcdefghijklmnopqrstuvwxyzABCDEFGHIJKLMNOPQRSTUVWXYZ0123456789._-"

/* A "-" at the start would be an option of another program. */
static bool is_safe(const char *text, const char *permitted)
{
    const size_t length = strlen(text);
    return length > 0 && length < ALR_MAX_ADDRESS_BYTES && text[0] != '-' && strspn(text, permitted) == length;
}

static bool read_destination(const char *text, struct alr_setup_options *options)
{
    const char *at = strchr(text, '@');
    options->destination = text;
    options->host = at == NULL ? text : at + 1;
    /* ":" and "%" are for IPv6 addresses. */
    return at != text && is_safe(text, NAME_CHARACTERS "@:%") && is_safe(options->host, NAME_CHARACTERS ":%");
}

/* A path is never a part of a remote command. A quote cannot be in a command line of Windows. */
static bool is_path(const char *text)
{
    const size_t length = strlen(text);
    return length > 0 && length < ALR_MAX_PATH_BYTES && strchr(text, '"') == NULL && text[length - 1] != '\\';
}

static bool read_option(const char *name, const char *value, struct alr_setup_options *options)
{
    if (strcmp(name, "--ssh-port") == 0) {
        return alr_parse_number(value, 1, MAX_PORT, &options->ssh_port);
    }
    if (strcmp(name, "--port") == 0) {
        return alr_parse_number(value, 1, MAX_PORT, &options->port);
    }
    if (strcmp(name, "--ssh-config") == 0) {
        options->config = value;
        return is_path(value);
    }
    if (strcmp(name, "--user") == 0) {
        options->user = value;
        return is_safe(value, NAME_CHARACTERS);
    }
    return false;
}

bool alr_setup_options_read(const struct alr_arguments *arguments, struct alr_setup_options *options)
{
    assert(arguments != NULL && options != NULL);
    *options = (struct alr_setup_options){0};
    /* The Target, then pairs of a name and a value. */
    if (arguments->count % 2 != 1 || arguments->count > ALR_MAX_SETUP_ARGUMENTS ||
        !read_destination(arguments->values[0], options)) {
        return false;
    }
    for (int i = 1; i < arguments->count; i += 2) {
        if (!read_option(arguments->values[i], arguments->values[i + 1], options)) {
            return false;
        }
    }
    return true;
}
