#ifndef ALR_PLATFORM_TERMINAL_H
#define ALR_PLATFORM_TERMINAL_H

/* Asks a person for a secret text. The questions and the answers go directly to the terminal, never
 * through stdin or stdout. So the program that started this one, for example an AI agent, cannot see them.
 *
 * Tests have no terminal. With ALR_TEST_PASSWORD_INPUT=1 the answers come from stdin, one in each line, and
 * no question is printed. Do not use this for real work, and do not name it in an error text. */

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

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

/* Starts a program from the folder of this program in a new terminal window and waits for its end. The program
 * gets <command> and <argument>, and only its stderr is the one of this process. For a test it gets no window,
 * but the stdin of this process. <argument> must have no quote and no backslash. */
enum alr_window_status alr_terminal_window(const char *program, const char *command, const char *argument,
                                           uint32_t wait_ms, int *code);

#endif
