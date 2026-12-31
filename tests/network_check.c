/* Prints "local" or "outside" for each address: network_check <address>... */

#include <stdio.h>
#include <stdlib.h>

#include "platform/io.h"
#include "platform/network.h"
#include "platform/platform.h"

int main(int argc, char *argv[])
{
    struct alr_arguments arguments;
    if (!alr_platform_start(argc, argv, &arguments) || !alr_io_start()) {
        return EXIT_FAILURE;
    }
    for (int i = 1; i < arguments.count; i++) {
        uint8_t address[ALR_IO_ADDRESS_BYTES];
        if (!alr_io_address_read(arguments.values[i], address) ||
            printf("%s\n", alr_network_local(address) ? "local" : "outside") < 0) {
            return EXIT_FAILURE;
        }
    }
    return fflush(stdout) == 0 ? EXIT_SUCCESS : EXIT_FAILURE;
}
