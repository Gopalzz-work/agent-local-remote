#ifndef ALR_TARGET_SERVER_H
#define ALR_TARGET_SERVER_H

#include <stdint.h>

struct alr_server_options {
    const char *folder;
    const char *address;
    uint16_t port; /* 0: the system selects a port. */
};

/* Serves Controllers until the process ends. Returns an exit code after an error at the start. */
int alr_server_run(const struct alr_server_options *options);

#endif
