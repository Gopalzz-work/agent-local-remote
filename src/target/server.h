#ifndef ALR_TARGET_SERVER_H
#define ALR_TARGET_SERVER_H

#include <stdbool.h>
#include <stdint.h>

#include "link/link.h"
#include "tls/tls.h"

struct alr_server_options {
    const char *folder;
    const char *address;
    const char *account; /* NULL: commands run in the account of the Target Tool. Only for a new version. */
    uint32_t parent;     /* The process of the old version that started this one, or 0. See target/update_run.h. */
    uint16_t port;       /* 0: the system selects a port. */
};

/* Serves Controllers until the process ends. Returns an exit code after an error at the start, or after the end
 * of a new version that this process started. */
int alr_server_run(const struct alr_server_options *options);

/* The ID of the key of the Controller on this connection. */
bool alr_server_controller(const struct alr_link *link, uint8_t id[ALR_TLS_KEY_ID_BYTES]);

/* The state folder of this Target Tool. */
const char *alr_server_folder(void);

/* Ends all connections soon, and then starts the new program file. No request runs at this time. */
void alr_server_update(void);

#endif
