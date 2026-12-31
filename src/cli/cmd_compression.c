#include <stdio.h>
#include <string.h>

#include "cli/client.h"
#include "cli/commands.h"
#include "cli/output.h"
#include "common/program.h"

enum { ANSWER_BYTES = 192 };

static int ask(const char *target, const uint8_t *setting, size_t size)
{
    char text[ANSWER_BYTES];
    struct alr_stream *stream = alr_client_request(ALR_OPERATION_COMPRESSION, target, setting, size);
    if (stream == NULL) {
        return ALR_EXIT_ERROR;
    }
    const struct alr_result *result = alr_stream_result(stream);
    while (result == NULL) {
        if (!alr_client_turn(false)) {
            return alr_client_report_lost();
        }
        result = alr_stream_result(stream);
    }
    if (result->status != ALR_STATUS_OK) {
        return alr_client_report(result);
    }
    const char *state = result->code == 1 ? "on" : "off";
    alr_output_data_text("compression", state);
    (void)snprintf(text, sizeof text, "Compression is %s for new connections.%s\n", state,
                   size == 0 ? "" : " Use alr stop to end the connection that is in use now.");
    return alr_output_text(text);
}

int alr_command_compression(const struct alr_arguments *arguments)
{
    const char *word = arguments->count == 2 ? arguments->values[1] : "";
    const bool on = strcmp(word, "on") == 0;
    const bool change = on || strcmp(word, "off") == 0;
    const uint8_t setting = on ? 1 : 0;
    if ((arguments->count != 1 && !change) || arguments->values[0][0] == '\0') {
        return ALR_EXIT_USAGE;
    }
    const int code = alr_client_open() ? ask(arguments->values[0], &setting, change ? 1 : 0) : ALR_EXIT_ERROR;
    alr_client_close();
    return code;
}
