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

/* If new connections use compression. It is on after the setup, and the state folder keeps the setting. */
bool alr_server_compression(void);
bool alr_server_set_compression(bool on);

/* The key ID of the Controller at the other end of <link>. Returns false if there is no such connection. */
bool alr_server_controller(const struct alr_link *link, uint8_t id[ALR_TLS_KEY_ID_BYTES]);

/* A number for the Controller at the other end of <link>. Two connections that are open never have the same one. */
uint16_t alr_server_place(const struct alr_link *link);

/* The process that the service manager knows: this one, or after an update the parent. Without it, the Target Tool
 * ends. */
uint32_t alr_server_service_process(void);

/* The state folder of this Target Tool. */
const char *alr_server_folder(void);

/* Ends all connections soon, and then starts the new program file. No request runs at this time. */
void alr_server_update(void);
/* Ends each connection of this Controller and all its requests. Remove its key from the list first. If <last> is
 * the stream of a request, its connection stays until the result of this request is sent. <last> can be NULL. */
void alr_server_remove(const uint8_t id[ALR_TLS_KEY_ID_BYTES], const struct alr_stream *last);

/* For some time, no new connection and no login is possible. The Target Tool removes itself in this time. */
void alr_server_refuse_all(void);

#endif
