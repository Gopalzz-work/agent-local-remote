#ifndef ALR_TARGET_OPERATIONS_H
#define ALR_TARGET_OPERATIONS_H

/* The operations of the Target Tool. To add one:
 *   1. Add its number to common/operations.h.
 *   2. Write its functions in a new file target/op_<name>.c.
 *   3. Add one line to the table in operations.c.
 *      An operation that uses a path of the person goes into file_operations, and its line in the other table has the
 *      functions of target/files.h. So it has only the rights of the person.
 *   4. If its array has more than 200 KB, get it with alr_start_memory and add the function to the list in
 *      operations.c. The test alr-target.memory finds larger static arrays.
 * The Broker sends each operation of a Target on with no change. */

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#include "common/operations.h"
#include "link/link.h"

struct alr_request {
    /* Less than ALR_MAX_REQUESTS, and different for each request that runs. An operation keeps its data
     * in a fixed array of its own, with this index. */
    size_t slot;
    const struct alr_operation *operation;
    struct alr_stream *stream;
    bool finished;
    bool changes; /* See struct alr_operation. It stays until the result is sent. */
    bool held; /* It starts after the hold. See alr_requests_hold. */
    bool root; /* ALR_OPERATION_AS_ROOT. */
    /* In the process for the files: the Controller of the request, for the limits of one Controller. */
    uint16_t controller;
    struct alr_result result;
};

struct alr_operation {
    uint16_t id;
    /* It runs a command, or it changes data. An update waits for its end. An update stops each other operation, and the
     * Controller can try that one again. */
    bool changes;
    /* Starts the work. <arguments> is valid only during this call. It comes from outside, so check it.
     * False means that the arguments are wrong. Then <stop> is not called. */
    bool (*start)(struct alr_request *request, const uint8_t *arguments, size_t size);
    /* Does a small part of the work, with no wait. Returns true if something moved. It is called again
     * and again until alr_request_finish. NULL if <start> always finishes the request. */
    bool (*step)(struct alr_request *request);
    /* Frees everything. It is called one time after each good start: at the end, after a cancel and
     * after a lost connection. The stream is possibly not valid. NULL if there is nothing to free. */
    void (*stop)(struct alr_request *request);
};

/* Ends the request. The result goes out after all data that was sent before. <text> can be "". */
void alr_request_finish(struct alr_request *request, enum alr_status status, uint32_t code, const char *text);

/* Gets the memory of all operations. Call it at the start. False: there is no memory. */
bool alr_operations_open(void);

/* NULL if this version does not know the operation. */
const struct alr_operation *alr_operation_find(uint16_t id);

/* The operations on the files of the person. The Target Tool never does one of them itself, because it has the rights of
 * root or the system. It gives them to another process: see target/files.h. Both functions are for that process. */
bool alr_file_operations_open(void);
const struct alr_operation *alr_file_operation_find(uint16_t id);

#endif
