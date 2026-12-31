#ifndef ALR_BROKER_SETUP_H
#define ALR_BROKER_SETUP_H

#include <stdbool.h>

#include "platform/platform.h"

/* Copies the Setup Kit to a Linux PC with the program ssh, and runs it there. A person runs this in a terminal
 * and types all passwords there. <window>: the terminal closes after the end, so wait for the person after
 * an error. Returns the exit code of the program. */
int alr_setup_run(const struct alr_arguments *arguments, bool window);

#endif
