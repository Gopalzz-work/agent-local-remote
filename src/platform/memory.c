#include "platform/memory.h"

#include <assert.h>
#include <stdlib.h>

void *alr_start_memory(size_t count, size_t size)
{
    assert(count > 0 && size > 0);
    /* NOLINTNEXTLINE(bugprone-unsafe-functions): only at the start. */
    return calloc(count, size);
}
