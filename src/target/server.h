#ifndef ALR_TARGET_SERVER_H
#define ALR_TARGET_SERVER_H

#include <stdbool.h>
#include <stdint.h>

#include "link/link.h"
#include "tls/tls.h"

struct alr_server_options {
    const char *folder;
    const char *address;
    uint16_t port; /* 0: the system selects a port. */
};

/* Serves Controllers until the process ends. Returns an exit code after an error at the start. */
int alr_server_run(const struct alr_server_options *options);

/* If new connections use compression. It is on after the setup, and the state folder keeps the setting. */
bool alr_server_compression(void);
bool alr_server_set_compression(bool on);

/* The ID of the key of the Controller on this connection. */
bool alr_server_controller(const struct alr_link *link, uint8_t id[ALR_TLS_KEY_ID_BYTES]);

#endif
