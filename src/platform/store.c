#include "platform/store.h"

enum { DECIMAL = 10 };

bool alr_store_number(const char *name, uint32_t *number)
{
    uint64_t value = 0;
    if (name[0] == '\0' || (name[0] == '0' && name[1] != '\0')) {
        return false;
    }
    for (size_t i = 0; name[i] != '\0'; i++) {
        if (name[i] < '0' || name[i] > '9') {
            return false;
        }
        value = (value * DECIMAL) + (uint64_t)(name[i] - '0');
        if (value > UINT32_MAX) {
            return false;
        }
    }
    *number = (uint32_t)value;
    return true;
}
