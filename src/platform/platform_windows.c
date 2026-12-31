#include "platform/platform.h"

#include <fcntl.h>
#include <io.h>
#include <stdio.h>

bool alr_platform_start(void)
{
    /* Text mode changes each LF to CR LF. */
    return _setmode(_fileno(stdout), _O_BINARY) != -1 &&
           _setmode(_fileno(stderr), _O_BINARY) != -1;
}
