#ifndef ALR_COMMON_SYSTEM_H
#define ALR_COMMON_SYSTEM_H

/* The packets of the operations for system data, processes and services.
 *
 * Arguments of the OPEN packet:
 *   SYSTEM_INFO, PROCESSES, SERVICES: none.
 *   STOP_PROCESS: the number of the process (4 bytes), from 1 to ALR_MAX_PROCESS_ID.
 *   SERVICE: enum alr_service_action (1 byte), then the name of the service.
 * The Controller sends no data. The Target sends text on channel 1. After an error, the result has the
 * status FAILED and a text.
 *
 * The text is UTF-8 with one or more tables, and it is the same on each system. The first line of a table
 * has the names of the fields. A tab is between two fields, and an empty line is between two tables. "-"
 * is a value that is not known. STOP_PROCESS sends one sentence and no table. */

enum alr_service_action { ALR_SERVICE_START = 1, ALR_SERVICE_STOP = 2, ALR_SERVICE_RESTART = 3 };

#define ALR_MAX_PROCESS_ID 2147483647U
#define ALR_SYSTEM_OUTPUT 1U

#endif
