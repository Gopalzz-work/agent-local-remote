#include "platform/account_linux.h"

#include <assert.h>
#include <grp.h>
#include <pwd.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include <unistd.h>

static const char fish_script[] = "exec $argv";

static const char *file_name(const char *path)
{
    const char *slash = strrchr(path, '/');
    return slash == NULL ? path : slash + 1;
}

/* An account can have a shell that starts nothing, such as nologin, or one with other rules. */
static const char *usable_shell(const char *shell)
{
    static const char *const known[] = {"sh", "bash", "dash", "ash", "zsh", "ksh", "mksh", "fish"};
    const char *name = file_name(shell);
    for (size_t i = 0; i < sizeof known / sizeof known[0]; i++) {
        if (strcmp(name, known[i]) == 0 && access(shell, X_OK) == 0) {
            return shell;
        }
    }
    return access("/bin/bash", X_OK) == 0 ? "/bin/bash" : "/bin/sh";
}

static bool put(struct alr_account *account, size_t *count, const char *name, const char *value)
{
    assert(*count < ALR_ACCOUNT_VARIABLES);
    char *text = account->text[*count];
    const int length = snprintf(text, sizeof account->text[*count], "%s=%s", name, value);
    if (length <= 0 || (size_t)length >= sizeof account->text[*count]) {
        return false;
    }
    account->variables[*count] = text;
    (*count)++;
    account->variables[*count] = NULL;
    return true;
}

/* Programs such as "systemctl --user" need this folder. It exists while the person is logged in. */
static bool put_session(struct alr_account *account, size_t *count)
{
    char path[ALR_MAX_PATH_BYTES];
    char bus[ALR_MAX_PATH_BYTES];
    struct stat data;
    (void)snprintf(path, sizeof path, "/run/user/%lu", (unsigned long)account->user); /* It always fits. */
    if (stat(path, &data) != 0 || !S_ISDIR(data.st_mode) || data.st_uid != account->user) {
        return true;
    }
    const int length = snprintf(bus, sizeof bus, "unix:path=%s/bus", path);
    if (length <= 0 || (size_t)length >= sizeof bus || !put(account, count, "XDG_RUNTIME_DIR", path)) {
        return false;
    }
    return stat(bus + strlen("unix:path="), &data) != 0 || put(account, count, "DBUS_SESSION_BUS_ADDRESS", bus);
}

static bool fill(struct alr_account *account, const struct passwd *entry)
{
    size_t count = 0;
    const char *shell = entry->pw_shell[0] == '\0' ? "/bin/sh" : entry->pw_shell;
    const char *usable = usable_shell(shell);
    if (strlen(entry->pw_name) >= sizeof account->name || strlen(usable) >= sizeof account->shell) {
        return false;
    }
    (void)snprintf(account->name, sizeof account->name, "%s", entry->pw_name); /* The size was checked. */
    (void)snprintf(account->shell, sizeof account->shell, "%s", usable);
    account->user = entry->pw_uid;
    account->group = entry->pw_gid;
    return put(account, &count, "HOME", entry->pw_dir) && put(account, &count, "USER", entry->pw_name) &&
           put(account, &count, "LOGNAME", entry->pw_name) && put(account, &count, "SHELL", shell) &&
           put_session(account, &count);
}

bool alr_account_select(const char *account)
{
    /* The programs have one thread, and this call is before each other use of the environment. */
    return getpwnam(account) != NULL &&          /* NOLINT(concurrency-mt-unsafe) */
           setenv(ALR_ACCOUNT, account, 1) == 0; /* NOLINT(concurrency-mt-unsafe) */
}

const char *alr_account_find(bool root, struct alr_account *account)
{
    assert(account != NULL);
    /* The programs have one thread. */
    const char *name = getenv(ALR_ACCOUNT); /* NOLINT(concurrency-mt-unsafe) */
    account->own = !root && (name == NULL || name[0] == '\0');
    if (account->own) {
        return NULL;
    }
    if (root && geteuid() != 0) {
        return "The Target Tool does not run as root, so it cannot start a command as root.";
    }
    const struct passwd *entry = getpwnam(root ? "root" : name); /* NOLINT(concurrency-mt-unsafe) */
    if (entry == NULL) {
        return "The user account for commands does not exist on the Target. Run the setup again.";
    }
    if (geteuid() != 0 && geteuid() != entry->pw_uid) {
        return "The Target Tool does not run as root, so it cannot use another user account.";
    }
    return fill(account, entry) ? NULL : "The data of the user account is too long.";
}

bool alr_account_become(const struct alr_account *account)
{
    assert(account != NULL && !account->own);
    if (geteuid() != 0) {
        return geteuid() == account->user; /* alr_account_find permits only this account. */
    }
    /* The groups first, because only root can change them. The last call must fail. */
    return initgroups(account->name, account->group) == 0 && setgid(account->group) == 0 &&
           setuid(account->user) == 0 && (account->user == 0 || setuid(0) != 0);
}

bool alr_account_limit(void)
{
    return true;
}

bool alr_account_refuse_links(void)
{
    return true;
}

const char *alr_account_script(const struct alr_account *account)
{
    return strcmp(file_name(account->shell), "fish") == 0 ? fish_script : "exec \"$@\"";
}
