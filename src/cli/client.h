#ifndef ALR_CLI_CLIENT_H
#define ALR_CLI_CLIENT_H

/* The connection of the CLI to the Broker. Each program run uses one. */

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#include "common/limits.h"
#include "common/operations.h"
#include "link/link.h"
#include "platform/platform.h"

/* Connects, and starts the Broker if none runs. */
bool alr_client_open(void);
/* Connects only if a Broker runs. <running> is false if there is none. */
bool alr_client_open_existing(bool *running);
/* Makes one try, and never starts a Broker. <endpoint> gets the name of the local connection. */
bool alr_client_try(char endpoint[ALR_MAX_PATH_BYTES]);

/* Starts a request. <target> is an IP address with an optional port, a name, or "" for an operation of
 * the Broker. NULL after an error. */
struct alr_stream *alr_client_request(uint16_t operation, const char *target, const uint8_t *arguments,
                                      size_t size);

/* For the options of a command on files or folders. If <option> is --root, each request of this program runs as root on
 * the Target, and the result is true. */
bool alr_client_root_option(const char *option);
/* For a command with no other option: <count> arguments, and then possibly --root. False: the arguments are wrong. */
bool alr_client_only_root(const struct alr_arguments *arguments, int count);

/* Moves data. Call it after each round that used the stream. <moved> tells if that round did something,
 * so that this call does not sleep. Returns false if the Broker is lost. */
bool alr_client_turn(bool moved);

/* Waits for the result of a request that sends and gets no data. NULL if the Broker is lost. */
const struct alr_result *alr_client_wait(const struct alr_stream *stream);

/* Prints the error of a result and returns the exit code of the CLI. */
int alr_client_report(const struct alr_result *result);
int alr_client_report_lost(void);

void alr_client_close(void);

/* Waits until the Broker ended. */
bool alr_client_wait_for_end(void);

#endif
