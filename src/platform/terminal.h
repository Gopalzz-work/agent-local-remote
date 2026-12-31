#ifndef ALR_PLATFORM_TERMINAL_H
#define ALR_PLATFORM_TERMINAL_H

/* Asks a person for a secret text. The questions and the answers go directly to the terminal, never
 * through stdin or stdout. So the program that started this one, for example an AI agent, cannot see them.
 *
 * Tests have no terminal. In a build with the CMake option ALR_TEST_INPUT, and with ALR_TEST_PASSWORD_INPUT=1, the
 * answers come from stdin, one in each line, and no question is printed. A release never has this option. Do not
 * name the variable in an error text. */

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

/* True if a test gives the answers. Always false in a release. */
bool alr_terminal_is_test(void);

/* Returns false if this process has no terminal. */
bool alr_terminal_open(void);
void alr_terminal_close(void);

void alr_terminal_tell(const char *text);
/* The terminal does not show the answer. An answer that is too long is cut to <size> - 1 bytes. Returns false
 * if the person stopped. The caller clears <answer>. */
bool alr_terminal_ask(const char *question, char *answer, size_t size);

enum alr_window_status {
    ALR_WINDOW_ENDED,
    ALR_WINDOW_NOT_STARTED,
    /* The program did not end in time. This function stopped it. */
    ALR_WINDOW_TIMEOUT
};

/* Starts a program in a new terminal window and waits for its end. <command> is the name of a program in the
 * folder of this program, then its arguments, then NULL. No argument can have a double quote, or a backslash at
 * its end. Only the stderr of the program is the one of this process. For a test it gets no window, but the
 * stdin of this process. */
enum alr_window_status alr_terminal_window(const char *const *command, uint32_t wait_ms, int *code);

#endif
