#include <errno.h>
#include <stdint.h>
#include <sys/types.h>
#include <unistd.h>

#include "platform/linux_common.h"

bool alr_linux_write_all(int descriptor, const void *data, size_t size)
{
    const uint8_t *bytes = data;
    size_t done = 0;
    /* Each pass writes something, or a signal came. */
    while (done < size) {
        const ssize_t part = write(descriptor, bytes + done, size - done);
        if (part < 0 && errno != EINTR) {
            return false;
        }
        done += part > 0 ? (size_t)part : 0;
    }
    return true;
}
