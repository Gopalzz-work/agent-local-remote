#include "platform/tree.h"

#include <dirent.h>
#include <errno.h>
#include <fcntl.h>
#include <stdio.h>
#include <string.h>
#include <sys/stat.h>
#include <unistd.h>

#include "common/bytes.h"
#include "platform/linux_common.h"

enum { NEW_FOLDER_MODE = 0777, OWNER_BITS = 0700, PERMISSION_BITS = 0777 };

static enum alr_tree_kind kind_of(const struct stat *data)
{
    if (S_ISDIR(data->st_mode)) {
        return ALR_TREE_FOLDER;
    }
    if (S_ISLNK(data->st_mode)) {
        return ALR_TREE_LINK;
    }
    return S_ISREG(data->st_mode) ? ALR_TREE_FILE : ALR_TREE_SPECIAL;
}

static uint32_t mode_of(const struct stat *data)
{
    return (uint32_t)data->st_mode & (uint32_t)PERMISSION_BITS;
}

/* Writes "<folder>/<name>". Returns the position of the name, or 0 if it does not fit. */
static size_t join(char *path, size_t folder, const char *name)
{
    const size_t start = folder + (folder > 0 && path[folder - 1] == '/' ? 0 : 1);
    const size_t length = strlen(name);
    if (start + length >= ALR_MAX_FILE_PATH_BYTES) {
        return 0;
    }
    path[start - 1] = '/';
    alr_copy(path + start, name, length + 1);
    return start;
}

enum alr_disk_status alr_tree_open(const char *path, struct alr_tree *tree)
{
    struct stat data;
    const size_t length = strlen(path);
    tree->depth = 0;
    tree->kind = ALR_TREE_NONE;
    if (length == 0 || length >= sizeof tree->path) {
        return ALR_DISK_BAD_PATH;
    }
    alr_copy(tree->path, path, length + 1);
    tree->name = length;
    tree->relative = length + (path[length - 1] == '/' ? 0 : 1);
    if (stat(path, &data) != 0) {
        return alr_linux_disk_reason(errno);
    }
    tree->kind = kind_of(&data);
    tree->mode = mode_of(&data);
    return tree->kind == ALR_TREE_SPECIAL ? ALR_DISK_SPECIAL : ALR_DISK_OK;
}

/* Opens the folder that is the entry at this time. */
static enum alr_disk_status enter(struct alr_tree *tree)
{
    if (tree->depth == ALR_MAX_TREE_DEPTH) {
        return ALR_DISK_DEEP;
    }
    const bool first = tree->depth == 0;
    const int above = first ? AT_FDCWD : dirfd((DIR *)tree->levels[tree->depth - 1].handle);
    /* Another program can put a link here after the check. Only the start of the walk can be a link. */
    const int folder = openat(above, first ? tree->path : tree->path + tree->name,
                              O_RDONLY | O_DIRECTORY | O_CLOEXEC | (first ? 0 : O_NOFOLLOW));
    if (folder == -1) {
        return alr_linux_disk_reason(errno);
    }
    DIR *list = fdopendir(folder);
    if (list == NULL) {
        const int error = errno;
        (void)close(folder); /* It was only for reading. */
        return alr_linux_disk_reason(error);
    }
    tree->levels[tree->depth] =
        (struct alr_tree_level){.handle = list, .length = strlen(tree->path), .mode = tree->mode};
    tree->depth++;
    return ALR_DISK_OK;
}

static void leave(struct alr_tree *tree)
{
    tree->depth--;
    const struct alr_tree_level *level = &tree->levels[tree->depth];
    (void)closedir((DIR *)level->handle); /* It was only for reading. */
    tree->path[level->length] = '\0';
    tree->mode = level->mode;
    tree->kind = ALR_TREE_FOLDER_END;
}

enum alr_disk_status alr_tree_next(struct alr_tree *tree)
{
    if (tree->kind == ALR_TREE_FOLDER) {
        const enum alr_disk_status status = enter(tree);
        if (status != ALR_DISK_OK) {
            return status;
        }
    }
    if (tree->depth == 0) {
        tree->kind = ALR_TREE_NONE;
        return ALR_DISK_OK;
    }
    const struct alr_tree_level *level = &tree->levels[tree->depth - 1];
    DIR *list = level->handle;
    tree->path[level->length] = '\0';
    errno = 0;
    /* The programs have one thread. NOLINTNEXTLINE(concurrency-mt-unsafe) */
    for (const struct dirent *item = readdir(list); item != NULL; item = readdir(list)) {
        struct stat data;
        if (strcmp(item->d_name, ".") != 0 && strcmp(item->d_name, "..") != 0) {
            if (fstatat(dirfd(list), item->d_name, &data, AT_SYMLINK_NOFOLLOW) == 0) {
                tree->name = join(tree->path, level->length, item->d_name);
                tree->kind = kind_of(&data);
                tree->mode = mode_of(&data);
                return tree->name == 0 ? ALR_DISK_BAD_PATH : ALR_DISK_OK;
            }
            if (errno != ENOENT) {
                return alr_linux_disk_reason(errno);
            }
        }
        errno = 0;
    }
    if (errno != 0) {
        return alr_linux_disk_reason(errno);
    }
    leave(tree);
    return ALR_DISK_OK;
}

void alr_tree_close(struct alr_tree *tree)
{
    while (tree->depth > 0) {
        leave(tree);
    }
    tree->kind = ALR_TREE_NONE;
}

enum alr_disk_status alr_tree_child(const char *folder, const char *name, char path[ALR_MAX_FILE_PATH_BYTES],
                                    enum alr_tree_kind *kind)
{
    struct stat data;
    const size_t length = strlen(folder);
    *kind = ALR_TREE_NONE;
    if (name[0] == '\0' || strcmp(name, ".") == 0 || strcmp(name, "..") == 0 || strchr(name, '/') != NULL) {
        return ALR_DISK_NAME;
    }
    if (length == 0 || length >= ALR_MAX_FILE_PATH_BYTES) {
        return ALR_DISK_BAD_PATH;
    }
    alr_copy(path, folder, length + 1);
    if (join(path, length, name) == 0) {
        return ALR_DISK_BAD_PATH;
    }
    if (lstat(path, &data) != 0) {
        return errno == ENOENT ? ALR_DISK_OK : alr_linux_disk_reason(errno);
    }
    *kind = kind_of(&data);
    return *kind == ALR_TREE_LINK ? ALR_DISK_LINK : ALR_DISK_OK;
}

enum alr_disk_status alr_tree_make_folder(const char *path, uint32_t mode, bool *made)
{
    char folder[ALR_MAX_FILE_PATH_BYTES];
    struct stat data;
    size_t length = strlen(path);
    *made = false;
    if (length == 0 || length >= sizeof folder) {
        return ALR_DISK_BAD_PATH;
    }
    alr_copy(folder, path, length + 1);
    while (length > 1 && folder[length - 1] == '/') {
        length--;
        folder[length] = '\0';
    }
    if (stat(folder, &data) == 0) {
        return S_ISDIR(data.st_mode) ? ALR_DISK_OK : ALR_DISK_NOT_FOLDER;
    }
    const enum alr_disk_status status = alr_linux_create_folders(folder);
    if (status != ALR_DISK_OK) {
        return status;
    }
    const bool exact = mode <= (uint32_t)PERMISSION_BITS;
    const mode_t first = exact ? (mode_t)(mode | (uint32_t)OWNER_BITS) : (mode_t)NEW_FOLDER_MODE;
    if (mkdir(folder, first) != 0 || (exact && chmod(folder, first) != 0)) {
        return alr_linux_disk_reason(errno);
    }
    *made = true;
    return ALR_DISK_OK;
}

enum alr_disk_status alr_tree_finish_folder(const char *path, uint32_t mode)
{
    const bool exact = mode <= (uint32_t)PERMISSION_BITS;
    return !exact || chmod(path, (mode_t)mode) == 0 ? ALR_DISK_OK : alr_linux_disk_reason(errno);
}
