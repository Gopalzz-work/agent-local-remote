#ifndef ALR_TARGET_FILES_H
#define ALR_TARGET_FILES_H

/* The operations on the files of the person.
 *
 * The Target Tool has the rights of root or the system, and a path can have a link that another program made. So the
 * Target Tool never opens a path of a request. Another process does it: "alr-target files", which has only the rights of
 * the person. The system then checks each open file, also if a link changes at that moment. The Target Tool only moves
 * the data between the two connections. docs/adr/0005 has the reasons.
 *
 * There is one process for the person and one for root (ALR_OPERATION_AS_ROOT). Each one starts with its first request,
 * serves all Controllers, and ends after ALR_FILES_IDLE_MS without work.
 *
 * The two sides are always the same version. They use the packets of link/link.h on the standard streams of the process.
 * The content of OPEN is the number of the Controller (2), the operation (2) and its arguments. The process of the person
 * is not trusted: another program of the person can change it. So its packets have the same checks as packets from the
 * network, and its result can only be one of an operation on files. */

#include "target/operations.h"

/* Gets the memory at the start. False: there is none. */
bool alr_files_open(void);

/* The functions of each operation in the table of operations.c. */
bool alr_files_start(struct alr_request *request, const uint8_t *arguments, size_t size);
bool alr_files_step(struct alr_request *request);
void alr_files_stop(struct alr_request *request);

/* One turn for the processes. Returns true if something moved. */
bool alr_files_turn(void);
/* Ends the processes, for a new version. No request runs at this time. */
void alr_files_close(void);

/* The program "alr-target files". Returns the exit code. */
int alr_file_process_run(void);

#endif
