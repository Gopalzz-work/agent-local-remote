#ifndef ALR_COMMON_UPDATE_H
#define ALR_COMMON_UPDATE_H

/* The operation UPDATE: a newer Broker gives the Target Tool a new program. These numbers never change, because
 * each version must be able to update each older one.
 *
 *   OPEN      the version of the new program as text
 *   Target    channel SYSTEM: the folder of its system in the Setup Kit, for example "linux-x64"
 *   Broker    channel 0: for the program and then for the setup script of this system: its size (8) and its
 *             SHA-256 hash (32). Then the program, the script, and END
 *   Target    channel WAITS, 1 byte: the new version is correct, but a command or a change of data did not end in
 *             ALR_UPDATE_HOLD_MS. So the Broker can send its other requests, and the old version does them
 *   RESULT    OK: the Target Tool starts the new program now, and all its connections end
 *             another status: the old version continues, and the text has the reason */

enum { ALR_UPDATE_SYSTEM = 1, ALR_UPDATE_WAITS = 2 };

enum { ALR_UPDATE_SIZE_BYTES = 8, ALR_UPDATE_FILE_BYTES = 40, ALR_UPDATE_HEAD_BYTES = 80 };

#endif
