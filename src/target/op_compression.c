#include "target/operations_list.h"

#include "target/server.h"

/* Shows or changes if new connections to this Target use compression. */

bool alr_compression_start(struct alr_request *request, const uint8_t *arguments, size_t size)
{
    if (size > 1 || (size == 1 && arguments[0] > 1)) {
        return false;
    }
    if (size == 1 && !alr_server_set_compression(arguments[0] == 1)) {
        alr_request_finish(request, ALR_STATUS_FAILED, 0, "The Target Tool cannot save the setting.");
        return true;
    }
    alr_request_finish(request, ALR_STATUS_OK, alr_server_compression() ? 1 : 0, "");
    return true;
}
