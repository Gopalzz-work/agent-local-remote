#include "target/run_options.h"

#include <string.h>

#include "common/bytes.h"
#include "common/program.h"
#include "common/run.h"

/* A field that can occur one time. */
static bool set_once(const char **place, const char *value)
{
    if (*place != NULL) {
        return false;
    }
    *place = value;
    return true;
}

static bool append(const char **list, size_t *count, const char *value)
{
    if (*count >= ALR_MAX_ARGUMENTS) {
        return false;
    }
    list[*count] = value;
    (*count)++;
    list[*count] = NULL;
    return true;
}

static bool add_field(struct alr_run_options *options, uint8_t tag, const char *value)
{
    const char *equals = strchr(value, '=');
    switch (tag) {
    case ALR_RUN_COMMAND:
        return set_once(&options->process.command, value);
    case ALR_RUN_ARGUMENT:
        return append(options->arguments, &options->argument_count, value);
    case ALR_RUN_SHELL:
        return value[0] != '\0' && set_once(&options->process.shell, value);
    case ALR_RUN_FOLDER:
        return value[0] != '\0' && set_once(&options->process.folder, value);
    case ALR_RUN_ENVIRONMENT:
        return equals != NULL && equals != value &&
               append(options->environment, &options->environment_count, value);
    case ALR_RUN_LIMIT:
        return options->limit_seconds == 0 &&
               alr_parse_number(value, 1, ALR_MAX_LIMIT_SECONDS, &options->limit_seconds);
    case ALR_RUN_CONTROLLER:
        return set_once(&options->controller, value);
    case ALR_RUN_ROOT:
        options->process.root = true;
        return value[0] == '\0';
    default:
        return false;
    }
}

bool alr_run_options_read(struct alr_run_options *options, const uint8_t *data, size_t size)
{
    size_t at = 0;
    options->used = 0;
    options->argument_count = 0;
    options->environment_count = 0;
    options->limit_seconds = 0;
    options->controller = NULL;
    options->arguments[0] = NULL;
    options->environment[0] = NULL;
    options->process = (struct alr_process_options){.arguments = options->arguments,
                                                    .environment = options->environment};
    while (size - at >= ALR_RUN_FIELD_BYTES) {
        const size_t length = alr_get_u16(data + at + 1);
        const uint8_t *value = data + at + ALR_RUN_FIELD_BYTES;
        char *text = options->text + options->used;
        if (length > size - at - ALR_RUN_FIELD_BYTES || memchr(value, '\0', length) != NULL ||
            length >= sizeof options->text - options->used) {
            return false;
        }
        alr_copy(text, value, length);
        text[length] = '\0';
        options->used += length + 1;
        if (!add_field(options, data[at], text)) {
            return false;
        }
        at += ALR_RUN_FIELD_BYTES + length;
    }
    const bool shell = options->process.command != NULL;
    return at == size && shell == (options->argument_count == 0) &&
           (shell || options->process.shell == NULL);
}
