#ifndef ALR_PLATFORM_PROGRAM_FILE_H
#define ALR_PLATFORM_PROGRAM_FILE_H

/* The file of the program that runs, and its replacement. All files are in the folder of the program:
 *   the program     its name never changes, so the service, the firewall rule and the Jobs always find it
 *   the new file    the received program, until alr_program_file_replace
 *   the new script  the same for the setup script beside the program, which the removal uses
 *   the old file    the program before that, until alr_program_file_keep or alr_program_file_restore
 * A Job can still run the old program. So Windows permits only a new name for it, and the next Target Tool
 * deletes it. */

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

enum alr_new_file { ALR_NEW_PROGRAM, ALR_NEW_SCRIPT, ALR_NEW_FILES };

/* Finds the paths. Call it at the start, because the system can later give another name for this process. On
 * Windows, it also deletes old files that no process uses. False: the program cannot be replaced. */
bool alr_program_file_start(void);
/* "" before the start. */
const char *alr_program_file_installed(void);
const char *alr_program_file_new(enum alr_new_file file);

/* The folder in the Setup Kit with the programs for this system, for example "linux-x64". */
const char *alr_program_file_system(void);

/* Writes a new file, one at a time. A file from before is deleted. */
bool alr_program_file_open(enum alr_new_file file);
bool alr_program_file_write(const uint8_t *data, size_t size);
/* The data is on the disk after success, and a program can start. */
bool alr_program_file_close(void);
/* Deletes the new files, if there are some. */
void alr_program_file_discard(void);

/* The new file becomes the program. After an error, the program is the same as before. */
bool alr_program_file_replace(void);
/* The old file becomes the program again. No process can run the new one at this time. */
bool alr_program_file_restore(void);
/* The new program works, so the old file is not necessary. */
void alr_program_file_keep(void);
/* The new script takes the place of the old one. A Target Tool that the setup did not install has none, and then the
 * new one is deleted. */
bool alr_program_file_replace_script(void);

#endif
