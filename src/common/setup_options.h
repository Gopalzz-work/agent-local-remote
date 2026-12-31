#ifndef ALR_COMMON_SETUP_OPTIONS_H
#define ALR_COMMON_SETUP_OPTIONS_H

/* The arguments of "alr setup". The CLI checks them, and gives them to the program in the window. */

#include <stdbool.h>
#include <stdint.h>

#include "platform/platform.h"

#define ALR_SETUP_USAGE                                                                                     \
    "alr setup [<user>@]<host> [--ssh-port <number>] [--ssh-config <file>]\n"                               \
    "                 [--port <number>] [--user <name>]"

struct alr_setup_options {
    const char *destination; /* For ssh: [<user>@]<host>. */
    const char *host;        /* The part of <destination> after the user. */
    const char *config;      /* NULL: ssh uses the normal files of the person. */
    const char *user;        /* NULL: the setup script selects the user. */
    uint32_t ssh_port;       /* 0: ssh selects the port. */
    uint32_t port;           /* 0: the setup script selects the port of the Target Tool. */
};

/* After success, each text is safe in a command line of this PC and of the Target. The options use the texts
 * of <arguments>. */
bool alr_setup_options_read(const struct alr_arguments *arguments, struct alr_setup_options *options);

#endif
