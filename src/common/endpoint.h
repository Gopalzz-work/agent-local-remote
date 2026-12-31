#ifndef ALR_COMMON_ENDPOINT_H
#define ALR_COMMON_ENDPOINT_H

/* Files in the state folder that the CLI, the Script library and the Broker share. */

/* The name of the local connection: a pipe on Windows, a socket on Linux. It exists while the Broker
 * accepts requests. */
#define ALR_ENDPOINT_FILE "broker.endpoint"
/* The Broker holds this lock until it ends. So only one Broker runs for each state folder. */
#define ALR_BROKER_LOCK_FILE "broker.lock"
/* The error messages of the last Broker. */
#define ALR_BROKER_ERROR_FILE "broker-error.log"

#endif
