#ifndef ALR_COMMON_OPERATIONS_H
#define ALR_COMMON_OPERATIONS_H

#include <stdint.h>

#include "common/limits.h"

/* The number of each operation in an OPEN packet. A number never gets a new meaning, because old
 * Controllers use it. */
enum alr_operation_id {
    /* Operations of the Target Tool. See target/operations.c. */
    ALR_OPERATION_PING = 1,
    /* See common/run.h. */
    ALR_OPERATION_RUN = 10,
    /* Files: 16 to 19. */
    ALR_OPERATION_READ = 16,
    ALR_OPERATION_WRITE = 17,
    ALR_OPERATION_EDIT = 18,
    /* The arguments are the number of another operation on files or folders, and then its arguments. It runs as root, and
     * not as the person who did the setup. Only on Linux. */
    ALR_OPERATION_AS_ROOT = 19,
    /* Jobs: 20 to 29. See common/job.h. */
    ALR_OPERATION_JOB_START = 20,
    ALR_OPERATION_JOB_LIST = 21,
    ALR_OPERATION_JOB_READ = 22,
    ALR_OPERATION_JOB_WAIT = 23,
    ALR_OPERATION_JOB_SEND = 24,
    ALR_OPERATION_JOB_STOP = 25,
    /* Folders. See common/found.h. */
    ALR_OPERATION_LIST = 32,
    ALR_OPERATION_FIND = 33,
    ALR_OPERATION_SEARCH = 34,
    ALR_OPERATION_MOVE = 35,
    ALR_OPERATION_DELETE = 36,
    /* The access to a Target. See common/access.h. */
    ALR_OPERATION_INTRODUCE = 44,
    ALR_OPERATION_CONTROLLERS = 45,
    ALR_OPERATION_REMOVE_CONTROLLER = 46,
    ALR_OPERATION_SET_PASSWORD = 47,
    ALR_OPERATION_LEAVE = 48,
    /* 60 to 69: see common/system.h. */
    ALR_OPERATION_SYSTEM_INFO = 60,
    ALR_OPERATION_PROCESSES = 61,
    ALR_OPERATION_STOP_PROCESS = 62,
    ALR_OPERATION_SERVICES = 63,
    ALR_OPERATION_SERVICE = 64,

    /* Copies of files and folders. See common/copy.h. 50 to 59 are for them. */
    ALR_OPERATION_PUT = 50,
    ALR_OPERATION_GET = 51,

    /* See common/update.h. Only the Broker sends it. */
    ALR_OPERATION_UPDATE = 70,

    /* Compression of the packets of new connections, for all Controllers. No argument: only the state. One
     * byte: 1 turns it on, 0 turns it off. The code of the result is the state after it. */
    ALR_OPERATION_COMPRESSION = 80,

    /* Operations of the Broker. See broker/operations.c. The request has no Target. */
    ALR_OPERATION_STOP_BROKER = 0x8001,
    /* From a newer CLI. The Broker stops only if no other program uses it. */
    ALR_OPERATION_REPLACE_BROKER = 0x8002
};

/* The result of a request. Every value except OK is an error of alr, not of a remote command. */
enum alr_status {
    ALR_STATUS_OK = 0,
    ALR_STATUS_FAILED = 1,
    ALR_STATUS_BAD_REQUEST = 2,
    ALR_STATUS_UNKNOWN_OPERATION = 3,
    ALR_STATUS_TOO_MANY = 4,
    ALR_STATUS_CANCELED = 5,
    /* The Broker has no connection to the Target. */
    ALR_STATUS_NO_CONNECTION = 6,
    ALR_STATUS_CONNECTION_LOST = 7,
    /* The Target does not know the key of the Controller. */
    ALR_STATUS_ACCESS_REFUSED = 8,
    /* The Controller does not know the key of the Target. */
    ALR_STATUS_UNKNOWN_TARGET = 9,
    /* The address belongs to another Target. */
    ALR_STATUS_DIFFERENT_TARGET = 10,
    /* The Target Tool starts a new version now. The operation did not start, or it stopped and changed nothing. So it
     * can be tried again. */
    ALR_STATUS_RESTARTS = 11,
    /* The Target Tool does not support the version of this Controller. */
    ALR_STATUS_CONTROLLER_TOO_OLD = 12,
    /* RUN: the command still runs, as a Job. The code is its number. See common/run.h. */
    ALR_STATUS_BECAME_JOB = 13
};

struct alr_result {
    uint32_t status;
    /* The meaning depends on the operation, for example an exit code. */
    uint32_t code;
    /* For a person or an agent. It ends with a null character. */
    char text[ALR_MAX_RESULT_TEXT_BYTES + 1];
};

#endif
