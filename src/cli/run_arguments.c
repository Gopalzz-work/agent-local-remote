#include "cli/run_arguments.h"

#include <string.h>

#include "common/bytes.h"
#include "common/program.h"
#include "common/run.h"

void alr_run_put(struct alr_run_fields *fields, enum alr_run_tag tag, const char *value)
{
    const size_t length = strlen(value);
    if (length > UINT16_MAX || ALR_RUN_FIELD_BYTES + length > sizeof fields->data - fields->used) {
        fields->full = true;
        return;
    }
    uint8_t *at = fields->data + fields->used;
    at[0] = (uint8_t)tag;
    alr_put_u16(at + 1, (uint16_t)length);
    alr_copy(at + ALR_RUN_FIELD_BYTES, value, length);
    fields->used += ALR_RUN_FIELD_BYTES + length;
}

/* The options that only "alr run" has. Returns the number of arguments that it used: 0 for another option. */
static int put_run_option(struct alr_run_fields *fields, const struct alr_arguments *arguments, int at, bool *input)
{
    uint32_t seconds = 0;
    if (strcmp(arguments->values[at], "--stdin") == 0) {
        *input = true;
        return 1;
    }
    if (strcmp(arguments->values[at], "--limit") == 0 && at + 1 < arguments->count &&
        alr_parse_number(arguments->values[at + 1], 1, ALR_MAX_LIMIT_SECONDS, &seconds)) {
        alr_run_put(fields, ALR_RUN_LIMIT, arguments->values[at + 1]);
        return 2;
    }
    return 0;
}

/* An option with a value. Returns false for an unknown name or a wrong value. */
static bool put_option(struct alr_run_fields *fields, const char *name, const char *value)
{
    const char *equals = strchr(value, '=');
    if (value[0] == '\0') {
        return false;
    }
    if (strcmp(name, "--shell") == 0) {
        alr_run_put(fields, ALR_RUN_SHELL, value);
        return true;
    }
    if (strcmp(name, "--cwd") == 0) {
        alr_run_put(fields, ALR_RUN_FOLDER, value);
        return true;
    }
    if (strcmp(name, "--env") == 0 && equals != NULL && equals != value) {
        alr_run_put(fields, ALR_RUN_ENVIRONMENT, value);
        return true;
    }
    return false;
}

bool alr_run_arguments(const struct alr_arguments *arguments, struct alr_run_fields *fields, bool *input)
{
    const char *const *values = arguments->values;
    int i = 1;
    bool shell = false;
    while (i < arguments->count && strncmp(values[i], "--", 2) == 0 && strcmp(values[i], "--exec") != 0) {
        const int used = input == NULL ? 0 : put_run_option(fields, arguments, i, input);
        if (used > 0) {
            i += used;
            continue;
        }
        if (strcmp(values[i], "--root") == 0) {
            alr_run_put(fields, ALR_RUN_ROOT, "");
            i++;
            continue;
        }
        if (i + 1 >= arguments->count || !put_option(fields, values[i], values[i + 1])) {
            return false;
        }
        shell = shell || strcmp(values[i], "--shell") == 0;
        i += 2;
    }
    if (arguments->count < 2 || values[0][0] == '\0' || i >= arguments->count) {
        return false;
    }
    if (strcmp(values[i], "--exec") != 0) {
        alr_run_put(fields, ALR_RUN_COMMAND, values[i]);
        return i + 1 == arguments->count;
    }
    for (int j = i + 1; j < arguments->count; j++) {
        alr_run_put(fields, ALR_RUN_ARGUMENT, values[j]);
    }
    return !shell && i + 1 < arguments->count && values[i + 1][0] != '\0';
}
