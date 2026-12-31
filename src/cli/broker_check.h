#ifndef ALR_CLI_BROKER_CHECK_H
#define ALR_CLI_BROKER_CHECK_H

/* "alr broker-check" is only for the Script library on Windows (script/broker.ts). Bun cannot read the owner of a pipe,
 * so it cannot know if the program behind the name in broker.endpoint is the Broker of this person.
 *
 *   1. This program connects, checks the owner, and prints the name of the pipe.
 *   2. The library connects to this name, sends nothing, and writes one line to this program.
 *   3. This program gets an answer on its own connection, and prints "same". So the Broker lived the full time. Only
 *      the Broker can make a pipe with this name while it lives, so the library has the correct program.
 *
 * Returns the exit code. */
int alr_broker_check(void);

#endif
