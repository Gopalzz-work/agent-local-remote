#ifndef ALR_PLATFORM_UNINSTALL_H
#define ALR_PLATFORM_UNINSTALL_H

/* Removes an installed Target Tool. The setup script does the work, because it also did the setup. The setup
 * put a copy of it beside the program. */

enum alr_uninstall_status {
    /* The script starts to work ALR_UNINSTALL_DELAY_SECONDS later, so that the result of the request arrives. */
    ALR_UNINSTALL_STARTED,
    /* The setup did not install the program that runs now, or it did not leave a script. */
    ALR_UNINSTALL_NOT_INSTALLED,
    ALR_UNINSTALL_FAILED
};

/* <state_folder> is the one that this Target Tool uses. */
enum alr_uninstall_status alr_uninstall_start(const char *state_folder);

#endif
