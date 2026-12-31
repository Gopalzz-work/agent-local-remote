#include "cli/log.h"

#include <assert.h>
#include <inttypes.h>
#include <stdio.h>
#include <string.h>

#include "common/limits.h"
#include "platform/files.h"
#include "platform/records.h"

enum { DATE_CHARS = 10, LINE_BYTES = 512, CODE_BYTES = 16 };

static struct {
    const char *command;
    const char *target;
    char folder[ALR_MAX_PATH_BYTES];
} entry;

/* An agent can forget the Target. Then the first argument is a command, which can have a password. */
static const char *safe_target(const char *target)
{
    static const char permitted[] = "abcdefghijklmnopqrstuvwxyzABCDEFGHIJKLMNOPQRSTUVWXYZ0123456789.:[]%_-@";
    if (target == NULL || target[0] == '\0') {
        return "-";
    }
    const size_t length = strlen(target);
    return length < ALR_MAX_ADDRESS_BYTES && strspn(target, permitted) == length ? target : "?";
}

static bool write_line(const char *state)
{
    char time[ALR_TIME_BYTES];
    char name[ALR_TIME_BYTES];
    char path[ALR_MAX_PATH_BYTES];
    char line[LINE_BYTES];
    if (!alr_record_time(time, sizeof time) ||
        snprintf(name, sizeof name, "%.*s.log", (int)DATE_CHARS, time) <= 0 ||
        !alr_path_join(entry.folder, name, path, sizeof path)) {
        return false;
    }
    const int length = snprintf(line, sizeof line, "%s\t%" PRIu32 "\t%s\t%s\t%s\n", time, alr_record_process(),
                                entry.target, entry.command, state);
    return length > 0 && (size_t)length < sizeof line &&
           alr_record_append(path, (const uint8_t *)line, (size_t)length);
}

bool alr_log_start(const char *folder, const char *command, const char *target)
{
    assert(folder != NULL && command != NULL);
    entry.command = command;
    entry.target = safe_target(target);
    if (!alr_path_join(folder, "log", entry.folder, sizeof entry.folder) || !alr_folder_create(entry.folder)) {
        return false;
    }
    alr_records_remove_old(entry.folder, ALR_LOG_KEEP_SECONDS);
    return write_line("started");
}

bool alr_log_end(uint32_t code)
{
    char text[CODE_BYTES];
    return snprintf(text, sizeof text, "%" PRIu32, code) > 0 && write_line(text);
}
