#ifndef ALR_COMMON_KNOWN_TARGETS_H
#define ALR_COMMON_KNOWN_TARGETS_H

/* The addresses and the names of the Targets, in one file in the state folder of the Controller. The key is
 * the identity of a Target. This list gives no access: see alr_trusted in access/identity.h.
 *
 * An address belongs to one key. A key can have many addresses and one name. Each function reads the file
 * again, because the CLI, the Broker and the login change it. */

#include <stdbool.h>
#include <stddef.h>

#include "common/address.h"
#include "common/limits.h"

/* Each line is "address <key> <address>" or "name <key> <name>". The newest address is the last one. */
#define ALR_KNOWN_TARGETS "known_targets"
#define ALR_KNOWN_ERROR "The file " ALR_KNOWN_TARGETS " in the state folder has an error or cannot be used."

/* 64 hexadecimal characters and the null character. */
#define ALR_KEY_TEXT_BYTES 65

struct alr_known_target {
    char key[ALR_KEY_TEXT_BYTES];         /* "": the Target is not in the list. */
    char name[ALR_MAX_NAME_CHARS + 1];    /* "": no name. */
    char address[ALR_ADDRESS_TEXT_BYTES]; /* The newest one. "": another Target has it now. */
};

/* A name never looks like an address. */
bool alr_name_valid(const char *text, size_t size);

/* Finds the Target of a name or an address that a person or an agent gave. Returns NULL, or the text of an
 * error. An address that is not in the list is not an error. For a name, <address> gets the newest address,
 * or an empty host if there is none. */
const char *alr_known_find(const char *folder, const char *text, size_t size, struct alr_address *address,
                           struct alr_known_target *known);
/* The same, but a name with no address is an error too. */
const char *alr_known_resolve(const char *folder, const char *text, size_t size, struct alr_address *address,
                              struct alr_known_target *known);

/* Makes <address> the newest address of a key that was checked. If the address belongs to another key, it
 * works only with <replace>. Returns false if the list does not have the address after the call. */
bool alr_known_seen(const char *folder, const char *key, const struct alr_address *address, bool replace);

/* Gives a name, or changes it. The name of a Target that has no address now is free. Returns NULL, or the
 * text of an error. */
const char *alr_known_set_name(const char *folder, const char *key, const char *name);

/* Removes the addresses and the name of a key. True if the list has none of them after the call. */
bool alr_known_forget(const char *folder, const char *key);

/* Copies all Targets. Returns false after an error. */
bool alr_known_list(const char *folder, struct alr_known_target targets[ALR_MAX_KNOWN_LINES], size_t *found);

#endif
