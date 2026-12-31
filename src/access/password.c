#include "access/password.h"

#include <assert.h>
#include <stdio.h>
#include <string.h>

#include "common/bytes.h"
#include "common/program.h"
#include "platform/terminal.h"
#include "tls/tls.h"

/* The text has the same form as in PostgreSQL:
 *   SCRAM-SHA-256$<iterations>:<salt>$<stored key>:<server key> */
#define PASSWORD_FILE "tools_password"
#define PREFIX "SCRAM-SHA-256$"

enum { KEY_CHARS = 44, SALT_CHARS = 24, FILE_BYTES = 256 };

_Static_assert(ALR_SALT_BYTES == 16U, "SALT_CHARS is wrong.");

const char *alr_password_problem(const char *password)
{
    assert(password != NULL);
    size_t length = 0;
    for (; password[length] != '\0'; length++) {
        /* Other characters can have more than one form in UTF-8, and not each keyboard has them. */
        if (password[length] < ' ' || password[length] > '~') {
            return "The Tools Password can have only English letters, digits, spaces and the signs of a US "
                   "keyboard.";
        }
    }
    if (length < ALR_MIN_PASSWORD_CHARS) {
        return "The Tools Password must have 12 characters or more.";
    }
    return length > ALR_MAX_PASSWORD_CHARS ? "The Tools Password is too long." : NULL;
}

_Static_assert(ALR_MIN_PASSWORD_CHARS == 12U, "The text above is wrong.");

const char *alr_password_ask_new(char password[ALR_PASSWORD_TEXT_BYTES])
{
    assert(password != NULL);
    char again[ALR_PASSWORD_TEXT_BYTES] = "";
    password[0] = '\0';
    if (!alr_terminal_ask("New Tools Password (12 characters or more): ", password, ALR_PASSWORD_TEXT_BYTES)) {
        return "No password was typed.";
    }
    const char *problem = alr_password_problem(password);
    if (problem != NULL) {
        return problem;
    }
    const bool same = alr_terminal_ask("The same password again: ", again, sizeof again) &&
                      strlen(password) == strlen(again) && alr_same_secret(password, again, strlen(password));
    alr_tls_clear(again, sizeof again);
    return same ? NULL : "The two passwords are different.";
}

bool alr_password_write(const char *folder, const struct alr_verifier *verifier)
{
    assert(folder != NULL && verifier != NULL);
    char path[ALR_MAX_PATH_BYTES];
    char salt[SALT_CHARS + 1];
    char stored[KEY_CHARS + 1];
    char server[KEY_CHARS + 1];
    char text[FILE_BYTES];
    int length = 0;
    if (!alr_folder_create(folder) || !alr_path_join(folder, PASSWORD_FILE, path, sizeof path)) {
        return false;
    }
    if (alr_base64_write(verifier->salt, sizeof verifier->salt, salt, sizeof salt) &&
        alr_base64_write(verifier->stored, sizeof verifier->stored, stored, sizeof stored) &&
        alr_base64_write(verifier->server, sizeof verifier->server, server, sizeof server)) {
        length = snprintf(text, sizeof text, PREFIX "%u:%s$%s:%s\n", (unsigned int)verifier->iterations, salt,
                          stored, server);
    }
    const bool written = length > 0 && (size_t)length < sizeof text &&
                         alr_file_write(path, (const uint8_t *)text, (size_t)length);
    alr_tls_clear(text, sizeof text);
    alr_tls_clear(stored, sizeof stored);
    alr_tls_clear(server, sizeof server);
    return written;
}

bool alr_password_derive(const char *password, struct alr_verifier *verifier)
{
    assert(password != NULL && verifier != NULL && alr_password_problem(password) == NULL);
    struct alr_scram_keys keys;
    *verifier = (struct alr_verifier){.iterations = ALR_PASSWORD_ITERATIONS};
    if (!alr_random_bytes(verifier->salt, sizeof verifier->salt) ||
        !alr_scram_derive(password, strlen(password), verifier->salt, sizeof verifier->salt,
                          verifier->iterations, &keys)) {
        return false;
    }
    alr_copy(verifier->stored, keys.stored, sizeof verifier->stored);
    alr_copy(verifier->server, keys.server, sizeof verifier->server);
    alr_tls_clear(&keys, sizeof keys);
    return true;
}

bool alr_password_save(const char *folder, const char *password)
{
    struct alr_verifier verifier;
    const bool written = alr_password_derive(password, &verifier) && alr_password_write(folder, &verifier);
    alr_tls_clear(&verifier, sizeof verifier);
    return written;
}

/* Reads base64 up to <end> and moves <text> after it. */
static bool read_part(char **text, char end, uint8_t *bytes, size_t size)
{
    char *stop = strchr(*text, end);
    size_t done = 0;
    if (stop == NULL || !alr_base64_read(*text, (size_t)(stop - *text), bytes, size, &done)) {
        return false;
    }
    *text = stop + 1;
    return done == size;
}

static bool read_verifier(char *text, struct alr_verifier *verifier)
{
    char *part = text + strlen(PREFIX);
    if (strncmp(text, PREFIX, strlen(PREFIX)) != 0) {
        return false;
    }
    char *end = strchr(part, ':');
    if (end == NULL) {
        return false;
    }
    *end = '\0';
    const bool known = alr_parse_number(part, ALR_PASSWORD_ITERATIONS, ALR_MAX_PASSWORD_ITERATIONS,
                                        &verifier->iterations);
    part = end + 1;
    return known && read_part(&part, '$', verifier->salt, sizeof verifier->salt) &&
           read_part(&part, ':', verifier->stored, sizeof verifier->stored) &&
           read_part(&part, '\n', verifier->server, sizeof verifier->server) && *part == '\0';
}

enum alr_file_status alr_password_load(const char *folder, struct alr_verifier *verifier)
{
    assert(folder != NULL && verifier != NULL);
    char path[ALR_MAX_PATH_BYTES];
    char text[FILE_BYTES];
    size_t size = 0;
    if (!alr_path_join(folder, PASSWORD_FILE, path, sizeof path)) {
        return ALR_FILE_FAILED;
    }
    enum alr_file_status status = alr_file_read(path, (uint8_t *)text, sizeof text - 1, &size);
    text[size] = '\0';
    if (status == ALR_FILE_OK && !read_verifier(text, verifier)) {
        status = ALR_FILE_FAILED;
    }
    alr_tls_clear(text, sizeof text);
    return status;
}
