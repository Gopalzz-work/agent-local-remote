#include "common/address.h"

#include <assert.h>
#include <string.h>

#include "common/bytes.h"
#include "common/program.h"

bool alr_address_parse(const char *text, size_t size, struct alr_address *address)
{
    assert(text != NULL && address != NULL);
    char copy[ALR_MAX_ADDRESS_BYTES];
    if (size == 0 || size >= sizeof copy || memchr(text, '\0', size) != NULL) {
        return false;
    }
    alr_copy(copy, text, size);
    copy[size] = '\0';

    char *host = copy;
    char *port = NULL;
    char *colon = strchr(copy, ':');
    if (copy[0] == '[') {
        char *end = strchr(copy, ']');
        if (end == NULL || (end[1] != '\0' && end[1] != ':')) {
            return false;
        }
        host = copy + 1;
        port = end[1] == ':' ? end + 2 : NULL;
        *end = '\0';
    } else if (colon != NULL && strchr(colon + 1, ':') == NULL) {
        port = colon + 1;
        *colon = '\0';
    }
    uint32_t number = ALR_DEFAULT_PORT;
    if (port != NULL && !alr_parse_number(port, 1, UINT16_MAX, &number)) {
        return false;
    }
    alr_copy(address->host, host, strlen(host) + 1);
    address->port = (uint16_t)number;
    return host[0] != '\0';
}
