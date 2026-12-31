#include "target/login_delay.h"

#include <assert.h>
#include <stdio.h>
#include <string.h>

#include "common/limits.h"
#include "common/program.h"
#include "platform/files.h"

/* The file has two numbers: the wrong passwords, and 1 while the delay did not end. */
#define DELAY_FILE "login_delay"

enum { FILE_BYTES = 32 };

struct state {
    uint32_t wrong;
    uint32_t waiting;
};

/* The end of the delay that runs now. The clock is only correct for this process. */
static bool end_known;
static uint64_t end;

static bool load(const char *path, struct state *state)
{
    char text[FILE_BYTES];
    size_t size = 0;
    *state = (struct state){0};
    const enum alr_file_status status = alr_file_read(path, (uint8_t *)text, sizeof text - 1, &size);
    if (status != ALR_FILE_OK) {
        return status == ALR_FILE_MISSING;
    }
    text[size] = '\0';
    char *space = strchr(text, ' ');
    char *line_end = strchr(text, '\n');
    if (space == NULL || line_end == NULL || space > line_end) {
        return false;
    }
    *space = '\0';
    *line_end = '\0';
    return alr_parse_number(text, 0, UINT32_MAX, &state->wrong) &&
           alr_parse_number(space + 1, 0, 1, &state->waiting);
}

static bool save(const char *path, const struct state *state)
{
    char text[FILE_BYTES];
    const int length = snprintf(text, sizeof text, "%u %u\n", (unsigned int)state->wrong,
                                (unsigned int)state->waiting);
    return length > 0 && (size_t)length < sizeof text &&
           alr_file_write(path, (const uint8_t *)text, (size_t)length);
}

static uint64_t delay_ms(uint32_t wrong)
{
    const uint32_t times = wrong / ALR_MAX_WRONG_PASSWORDS;
    const uint32_t doublings = times == 0 ? 0 : times - 1;
    const uint64_t seconds = (uint64_t)ALR_FIRST_LOCKOUT_SECONDS
                             << (doublings < ALR_MAX_LOCKOUT_DOUBLINGS ? doublings : ALR_MAX_LOCKOUT_DOUBLINGS);
    return (seconds < ALR_MAX_LOCKOUT_SECONDS ? seconds : ALR_MAX_LOCKOUT_SECONDS) * 1000U;
}

bool alr_login_delay(const char *folder, uint64_t now, uint32_t *seconds)
{
    assert(folder != NULL && seconds != NULL);
    char path[ALR_MAX_PATH_BYTES];
    struct state state;
    *seconds = 0;
    if (!alr_path_join(folder, DELAY_FILE, path, sizeof path) || !load(path, &state)) {
        return false;
    }
    if (state.waiting == 0) {
        end_known = false;
        return true;
    }
    if (!end_known) {
        end_known = true;
        end = now + delay_ms(state.wrong);
    }
    if (now < end) {
        *seconds = (uint32_t)((end - now + 999U) / 1000U);
        return true;
    }
    end_known = false;
    state.waiting = 0;
    return save(path, &state);
}

bool alr_login_delay_count(const char *folder, uint64_t now)
{
    assert(folder != NULL);
    char path[ALR_MAX_PATH_BYTES];
    struct state state;
    if (!alr_path_join(folder, DELAY_FILE, path, sizeof path) || !load(path, &state)) {
        return false;
    }
    state.wrong += state.wrong < UINT32_MAX ? 1U : 0U;
    state.waiting = state.wrong % ALR_MAX_WRONG_PASSWORDS == 0 ? 1U : 0U;
    end_known = state.waiting == 1;
    end = now + delay_ms(state.wrong);
    return save(path, &state);
}

bool alr_login_delay_clear(const char *folder)
{
    assert(folder != NULL);
    char path[ALR_MAX_PATH_BYTES];
    end_known = false;
    return alr_path_join(folder, DELAY_FILE, path, sizeof path) && alr_file_remove(path);
}
