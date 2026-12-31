#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "cli/client.h"
#include "cli/commands.h"
#include "cli/output.h"
#include "common/access.h"
#include "common/bytes.h"
#include "common/known_targets.h"
#include "common/program.h"
#include "common/safe_text.h"
#include "platform/terminal.h"

/* The commands that show and change the access to a Target. The packets are in common/access.h. */

enum {
    KEY_BYTES = 32,
    KEY_CHARS = 2 * KEY_BYTES,
    SHOWN_CHARS = 16, /* Sufficient for a person. --remove accepts each start of the ID from MIN_CHARS. */
    MIN_CHARS = 8,
    TIME_BYTES = 32,
    LINE_BYTES = SHOWN_CHARS + (2 * TIME_BYTES) + ALR_MAX_ADDRESS_BYTES + 16,
    ANSWER_BYTES = ALR_MAX_ADDRESS_BYTES + 256,
    POLL_MS = 500
};

struct controller {
    bool asks; /* This Controller. */
    uint8_t key[KEY_BYTES];
    char id[KEY_CHARS + 1];
    char added[TIME_BYTES];
    char connected[TIME_BYTES];
    char name[ALR_MAX_ADDRESS_BYTES];
};

static struct controller controllers[ALR_MAX_TRUSTED_KEYS];
static size_t count;

/* Takes a text with its size in front of it. */
static bool take_time(const struct alr_chunk *chunk, size_t *at, char time[TIME_BYTES])
{
    if (*at >= chunk->size) {
        return false;
    }
    const size_t length = chunk->data[*at];
    if (length >= TIME_BYTES || length > chunk->size - *at - 1) {
        return false;
    }
    alr_copy(time, chunk->data + *at + 1, length);
    time[length] = '\0';
    alr_safe_text(time, ALR_SAFE_NAME);
    *at += length + 1;
    return true;
}

static void add_controller(const struct alr_chunk *chunk)
{
    static const char digits[] = "0123456789abcdef";
    size_t at = 1 + KEY_BYTES;
    if (count == ALR_MAX_TRUSTED_KEYS || chunk->size < at) {
        return;
    }
    struct controller *controller = &controllers[count];
    controller->asks = (chunk->data[0] & (uint8_t)ALR_CONTROLLER_ASKS) != 0;
    alr_copy(controller->key, chunk->data + 1, KEY_BYTES);
    for (size_t i = 0; i < KEY_BYTES; i++) {
        const uint32_t byte = controller->key[i];
        controller->id[2 * i] = digits[byte >> 4U];
        controller->id[(2 * i) + 1] = digits[byte & 0x0FU];
    }
    controller->id[KEY_CHARS] = '\0';
    if (!take_time(chunk, &at, controller->added) || !take_time(chunk, &at, controller->connected) ||
        chunk->size - at >= sizeof controller->name) {
        return;
    }
    alr_copy(controller->name, chunk->data + at, chunk->size - at);
    controller->name[chunk->size - at] = '\0';
    alr_safe_text(controller->name, ALR_SAFE_NAME);
    count++;
}

/* Sends one request with no data and waits for its result. Each data packet of the answer is a Controller.
 * Returns false after an error of the Broker, which is already printed. */
static bool request(uint16_t operation, const char *target, const uint8_t *arguments, size_t size,
                    struct alr_result *answer)
{
    struct alr_stream *stream = alr_client_request(operation, target, arguments, size);
    bool ended = false;
    if (stream == NULL) {
        return false;
    }
    const struct alr_result *result = alr_stream_result(stream);
    while (result == NULL) {
        struct alr_chunk chunk;
        const bool received = alr_stream_peek(stream, &chunk);
        if (received) {
            add_controller(&chunk);
            alr_stream_consume(stream, chunk.size);
        }
        const bool sent = !ended && alr_stream_end(stream);
        ended = ended || sent;
        if (!alr_client_turn(received || sent)) {
            (void)alr_client_report_lost(); /* The caller gives the exit code. */
            return false;
        }
        result = alr_stream_result(stream);
    }
    *answer = *result;
    alr_stream_release(stream);
    return true;
}

/* The same, but each error is printed. */
static bool good_request(uint16_t operation, const char *target, const uint8_t *arguments, size_t size,
                         struct alr_result *answer)
{
    if (!request(operation, target, arguments, size, answer)) {
        return false;
    }
    if (answer->status != ALR_STATUS_OK) {
        (void)alr_client_report(answer); /* The caller gives the exit code. */
        return false;
    }
    return true;
}

static const char *or_mark(const char *value)
{
    return value[0] == '\0' ? "-" : value;
}

static int print_controllers(void)
{
    int code = alr_output_text("name\tid\tadded\tlast_connection\tthis_controller\n");
    alr_output_data_number("count", count);
    alr_output_list("controllers");
    for (size_t i = 0; i < count && code == EXIT_SUCCESS; i++) {
        char line[LINE_BYTES];
        const struct controller *controller = &controllers[i];
        /* Each value has a limit, so the line fits. */
        (void)snprintf(line, sizeof line, "%s\t%.*s\t%s\t%s\t%s\n", or_mark(controller->name), (int)SHOWN_CHARS,
                       controller->id, or_mark(controller->added), or_mark(controller->connected),
                       controller->asks ? "yes" : "no");
        code = alr_output_text(line);
        alr_output_row();
        alr_output_row_known("name", controller->name);
        alr_output_row_known("id", controller->id);
        alr_output_row_known("added", controller->added);
        alr_output_row_known("last_connection", controller->connected);
        alr_output_row_bool("this_controller", controller->asks);
    }
    return code;
}

/* <text> is a full name or the start of an ID. A name is not always different, but an ID is. */
static bool matches(const struct controller *controller, const char *text)
{
    const size_t length = strlen(text);
    return strcmp(controller->name, text) == 0 ||
           (length >= MIN_CHARS && length <= KEY_CHARS && strncmp(controller->id, text, length) == 0);
}

static int remove_controller(const char *target, const char *text)
{
    const struct controller *found = NULL;
    struct alr_result answer;
    char line[ANSWER_BYTES];
    for (size_t i = 0; i < count; i++) {
        if (!matches(&controllers[i], text)) {
            continue;
        }
        if (found != NULL) {
            return alr_program_error("More than one Controller has this name. Use the id from the list.");
        }
        found = &controllers[i];
    }
    if (found == NULL) {
        return alr_program_error("The Target has no Controller with this name or id. Use a full name, or 8 or more "
                                 "characters of an id.");
    }
    if (found->asks) {
        return alr_program_error("This is the Controller that you use now. To remove it, use alr remove.");
    }
    if (!good_request(ALR_OPERATION_REMOVE_CONTROLLER, target, found->key, KEY_BYTES, &answer)) {
        return ALR_EXIT_ERROR;
    }
    alr_output_data_text("name", found->name);
    alr_output_data_text("id", found->id);
    (void)snprintf(line, sizeof line,
                   "The Controller %s (%.*s) has no access now. A person can connect it again with the Tools Password.\n",
                   or_mark(found->name), (int)SHOWN_CHARS, found->id); /* It fits. */
    return alr_output_text(line);
}

static int list_or_remove(const char *target, const char *text)
{
    struct alr_result answer;
    if (!alr_client_open() || !good_request(ALR_OPERATION_CONTROLLERS, target, NULL, 0, &answer)) {
        return ALR_EXIT_ERROR;
    }
    return text == NULL ? print_controllers() : remove_controller(target, text);
}

int alr_command_controllers(const struct alr_arguments *arguments)
{
    const bool remove = arguments->count == 3 && strcmp(arguments->values[1], "--remove") == 0;
    if ((arguments->count != 1 && !remove) || arguments->values[0][0] == '\0') {
        return ALR_EXIT_USAGE;
    }
    const int code = list_or_remove(arguments->values[0], remove ? arguments->values[2] : NULL);
    alr_client_close();
    return code;
}

/* Finds an error before the person types something. */
static bool has_access(const char *target)
{
    struct alr_result answer;
    const bool good = alr_client_open() && good_request(ALR_OPERATION_PING, target, NULL, 0, &answer);
    alr_client_close();
    return good;
}

/* The person types the password in a window that the agent cannot read. */
int alr_command_password(const struct alr_arguments *arguments)
{
    int code = ALR_EXIT_ERROR;
    char line[ANSWER_BYTES];
    if (arguments->count != 1 || arguments->values[0][0] == '\0') {
        return ALR_EXIT_USAGE;
    }
    const char *target = arguments->values[0];
    if (!has_access(target)) {
        return ALR_EXIT_ERROR;
    }
    const char *const command[] = {"alr-broker", "password-window", target, NULL};
    switch (alr_terminal_window(command, ALR_ASK_PASSWORD_MS, &code)) {
    case ALR_WINDOW_ENDED:
        break;
    case ALR_WINDOW_TIMEOUT:
        return alr_program_error("Nobody typed the new Tools Password in the window in time.");
    default:
        return alr_program_error("No window can open here. The person must run this command in a terminal: "
                                 "alr-broker password <target>");
    }
    if (code != EXIT_SUCCESS) {
        return ALR_EXIT_ERROR; /* The window printed the error. */
    }
    (void)snprintf(line, sizeof line, "The Tools Password of %s is changed. The Controllers keep their access.\n",
                   target); /* A Target that answered has a short text. */
    return alr_output_text(line);
}

/* The Target Tool does not know this Controller now. So it refuses each connection until it ends. */
static bool wait_for_removal(const char *target)
{
    const uint64_t end = alr_platform_now_ms() + ALR_UNINSTALL_MS;
    while (alr_platform_now_ms() < end) {
        struct alr_result answer;
        alr_platform_sleep_ms(POLL_MS);
        if (!request(ALR_OPERATION_PING, target, NULL, 0, &answer)) {
            return false;
        }
        if (answer.status == ALR_STATUS_NO_CONNECTION) {
            return true;
        }
    }
    return false;
}

/* After the removal, the Controller does not know the name. So it needs the address for the wait. */
static bool find_address(const char *target, char text[ALR_ADDRESS_TEXT_BYTES])
{
    char folder[ALR_MAX_PATH_BYTES];
    struct alr_address address;
    struct alr_known_target known;
    if (!alr_state_folder(folder, sizeof folder)) {
        return false;
    }
    const char *problem = alr_known_resolve(folder, target, strlen(target), &address, &known);
    if (problem != NULL) {
        (void)alr_program_error(problem); /* The caller gives the exit code. */
        return false;
    }
    alr_address_text(&address, text);
    return true;
}

static int remove_access(const char *target)
{
    struct alr_result answer;
    char line[ANSWER_BYTES];
    char address[ALR_ADDRESS_TEXT_BYTES];
    if (!alr_client_open() || !find_address(target, address) ||
        !good_request(ALR_OPERATION_LEAVE, target, NULL, 0, &answer)) {
        return ALR_EXIT_ERROR;
    }
    const char *text = "Other Controllers have access, so the Target Tool stays.";
    if (answer.code == ALR_LEFT_AND_REMOVES) {
        if (!wait_for_removal(address)) {
            return alr_program_error("This Controller has no access now, but the Target Tool still answers. Remove it on "
                                     "the Target: run setup.ps1 -Remove or sh setup.sh --remove from the Setup Kit.");
        }
        text = "It was the last one, so the Target Tool removes itself. Its service stopped, and its files, settings and "
               "firewall rule are deleted now.";
    } else if (answer.code != ALR_LEFT) {
        text = "It was the last one. The Setup Kit did not install this Target Tool, so stop it by hand.";
    }
    alr_output_data_number("toolRemoved", answer.code == ALR_LEFT_AND_REMOVES ? 1 : 0);
    (void)snprintf(line, sizeof line, "This Controller has no access to %s now. %s\n", target, text); /* It fits. */
    return alr_output_text(line);
}

int alr_command_remove(const struct alr_arguments *arguments)
{
    if (arguments->count != 1 || arguments->values[0][0] == '\0') {
        return ALR_EXIT_USAGE;
    }
    const int code = remove_access(arguments->values[0]);
    alr_client_close();
    return code;
}
