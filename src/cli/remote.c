#include "cli/remote.h"

#include <inttypes.h>
#include <stdio.h>
#include <string.h>

#include "common/bytes.h"
#include "common/program.h"
#include "common/run.h"

static void put_field(struct alr_remote_fields *fields, enum alr_run_tag tag, const char *value)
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

/* An option with a value. Returns false for an unknown name or a wrong value. */
static bool put_option(struct alr_remote_fields *fields, const char *name, const char *value)
{
    const char *equals = strchr(value, '=');
    if (value[0] == '\0') {
        return false;
    }
    if (strcmp(name, "--shell") == 0) {
        put_field(fields, ALR_RUN_SHELL, value);
        return true;
    }
    if (strcmp(name, "--cwd") == 0) {
        put_field(fields, ALR_RUN_FOLDER, value);
        return true;
    }
    if (strcmp(name, "--env") == 0 && equals != NULL && equals != value) {
        put_field(fields, ALR_RUN_ENVIRONMENT, value);
        return true;
    }
    return false;
}

bool alr_remote_command(const struct alr_arguments *arguments, int first, struct alr_remote_fields *fields,
                        bool *input)
{
    const char *const *values = arguments->values;
    int i = first;
    bool shell = false;
    while (i < arguments->count && strncmp(values[i], "--", 2) == 0 && strcmp(values[i], "--exec") != 0) {
        if (input != NULL && strcmp(values[i], "--stdin") == 0) {
            *input = true;
            i++;
            continue;
        }
        if (i + 1 >= arguments->count || !put_option(fields, values[i], values[i + 1])) {
            return false;
        }
        shell = shell || strcmp(values[i], "--shell") == 0;
        i += 2;
    }
    if (arguments->count <= first || values[0][0] == '\0' || i >= arguments->count) {
        return false;
    }
    if (strcmp(values[i], "--exec") != 0) {
        put_field(fields, ALR_RUN_COMMAND, values[i]);
        return i + 1 == arguments->count;
    }
    for (int j = i + 1; j < arguments->count; j++) {
        put_field(fields, ALR_RUN_ARGUMENT, values[j]);
    }
    return !shell && i + 1 < arguments->count && values[i + 1][0] != '\0';
}

void alr_remote_print(struct alr_remote_output *output, const struct alr_chunk *chunk)
{
    FILE *file = chunk->channel == ALR_RUN_STDERR ? stderr : stdout;
    output->failed = fwrite(chunk->data, 1, chunk->size, file) != chunk->size || fflush(file) != 0;
    output->line_open = chunk->data[chunk->size - 1] != '\n';
}

void alr_remote_start_line(struct alr_remote_output *output)
{
    if (output->line_open) {
        (void)fputc('\n', stderr); /* The exit code reports the error, also when stderr is closed. */
        output->line_open = false;
    }
}

int alr_remote_exit_code(struct alr_remote_output *output, uint32_t code)
{
    /* Some systems and shells keep only the lowest 8 bits. Then a larger code can look like an error of
     * alr, or like a success. */
    if (code >= ALR_EXIT_ERROR) {
        alr_remote_start_line(output);
        (void)fprintf(stderr, "note: The command returned exit code %" PRIu32 " (0x%" PRIX32 ").\n", code,
                      code); /* A closed stderr changes nothing. */
    }
    return (int)code;
}
