#include "common/release.h"

#include <stddef.h>
#include <stdint.h>

enum { NUMBERS = 3, MAX_DIGITS = 6 };

static bool read_version(const char *text, uint32_t numbers[NUMBERS])
{
    size_t at = 0;
    for (size_t i = 0; i < NUMBERS; i++) {
        size_t digits = 0;
        numbers[i] = 0;
        while (text[at] >= '0' && text[at] <= '9') {
            if (digits == MAX_DIGITS) {
                return false;
            }
            numbers[i] = numbers[i] * 10U + (uint32_t)(text[at] - '0');
            digits++;
            at++;
        }
        if (digits == 0 || text[at] != (i + 1 < NUMBERS ? '.' : '\0')) {
            return false;
        }
        at++;
    }
    return true;
}

bool alr_release_newer(const char *version, const char *other)
{
    uint32_t left[NUMBERS];
    uint32_t right[NUMBERS];
    if (!read_version(version, left) || !read_version(other, right)) {
        return false;
    }
    for (size_t i = 0; i < NUMBERS; i++) {
        if (left[i] != right[i]) {
            return left[i] > right[i];
        }
    }
    return false;
}
