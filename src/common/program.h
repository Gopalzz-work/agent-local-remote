#ifndef ALR_COMMON_PROGRAM_H
#define ALR_COMMON_PROGRAM_H

/* Handles the arguments that the three programs have in common.
 * Returns the exit code of the program. */
int alr_program_run(const char *name, int argc, char *const argv[]);

#endif
