#include "platform/tree.h"

#include <string.h>
#include <wchar.h>

#include "common/bytes.h"
#include "platform/windows_common.h"

enum { NAME_BYTES = MAX_PATH * 3, DEVICE_CHARS = 8 };

static enum alr_tree_kind kind_of(DWORD attributes, DWORD tag)
{
    if ((attributes & FILE_ATTRIBUTE_REPARSE_POINT) != 0) {
        /* Links and junctions stand for another name. Cloud files and compressed files do not. */
        if (IsReparseTagNameSurrogate(tag)) {
            return ALR_TREE_LINK;
        }
        if (tag == IO_REPARSE_TAG_AF_UNIX || tag == IO_REPARSE_TAG_APPEXECLINK) {
            return ALR_TREE_SPECIAL;
        }
    }
    return (attributes & FILE_ATTRIBUTE_DIRECTORY) != 0 ? ALR_TREE_FOLDER : ALR_TREE_FILE;
}

static bool is_separator(char letter)
{
    return letter == '\\' || letter == '/';
}

/* Writes "<folder>\<name>". Returns the position of the name, or 0 if it does not fit. */
static size_t join(char *path, size_t folder, const char *name)
{
    const size_t start = folder + (folder > 0 && is_separator(path[folder - 1]) ? 0 : 1);
    const size_t length = strlen(name);
    if (start + length >= ALR_MAX_FILE_PATH_BYTES) {
        return 0;
    }
    path[start - 1] = '\\';
    alr_copy(path + start, name, length + 1);
    return start;
}

enum alr_disk_status alr_tree_open(const char *path, struct alr_tree *tree)
{
    wchar_t wide[ALR_WINDOWS_PATH_CHARS];
    const size_t length = strlen(path);
    tree->depth = 0;
    tree->kind = ALR_TREE_NONE;
    tree->mode = ALR_DISK_MODE_DEFAULT;
    if (length == 0 || length >= sizeof tree->path) {
        return ALR_DISK_BAD_PATH;
    }
    alr_copy(tree->path, path, length + 1);
    tree->name = length;
    tree->relative = length + (is_separator(path[length - 1]) ? 0 : 1);
    const enum alr_disk_status status = alr_windows_disk_path(path, wide);
    if (status != ALR_DISK_OK) {
        return status;
    }
    const DWORD attributes = GetFileAttributesW(wide);
    if (attributes == INVALID_FILE_ATTRIBUTES) {
        return alr_windows_disk_reason(GetLastError());
    }
    tree->kind = (attributes & FILE_ATTRIBUTE_DIRECTORY) != 0 ? ALR_TREE_FOLDER : ALR_TREE_FILE;
    return ALR_DISK_OK;
}

/* Opens the folder that is the entry at this time. The system gives the first entry with it. <found> is
 * false if there is none. */
static enum alr_disk_status enter(struct alr_tree *tree, WIN32_FIND_DATAW *data, bool *found)
{
    wchar_t wide[ALR_WINDOWS_PATH_CHARS + 2];
    if (tree->depth == ALR_MAX_TREE_DEPTH) {
        return ALR_DISK_DEEP;
    }
    const enum alr_disk_status status = alr_windows_disk_path(tree->path, wide);
    if (status != ALR_DISK_OK) {
        return status;
    }
    const size_t length = wcslen(wide);
    alr_copy(wide + length, wide[length - 1] == L'\\' ? L"*" : L"\\*",
             (wide[length - 1] == L'\\' ? 2 : 3) * sizeof *wide);
    HANDLE list = FindFirstFileExW(wide, FindExInfoBasic, data, FindExSearchNameMatch, NULL, FIND_FIRST_EX_LARGE_FETCH);
    *found = list != INVALID_HANDLE_VALUE;
    if (!*found && GetLastError() != ERROR_FILE_NOT_FOUND) {
        return alr_windows_disk_reason(GetLastError());
    }
    tree->levels[tree->depth] = (struct alr_tree_level){
        .handle = *found ? list : NULL, .length = strlen(tree->path), .mode = ALR_DISK_MODE_DEFAULT};
    tree->depth++;
    return ALR_DISK_OK;
}

static void leave(struct alr_tree *tree)
{
    tree->depth--;
    const struct alr_tree_level *level = &tree->levels[tree->depth];
    if (level->handle != NULL) {
        (void)FindClose(level->handle); /* It was only for reading. */
    }
    tree->path[level->length] = '\0';
    tree->kind = ALR_TREE_FOLDER_END;
}

static enum alr_disk_status take(struct alr_tree *tree, size_t folder, const WIN32_FIND_DATAW *data)
{
    char name[NAME_BYTES];
    if (!alr_windows_narrow(data->cFileName, name, sizeof name)) {
        return ALR_DISK_NAME;
    }
    tree->name = join(tree->path, folder, name);
    tree->kind = kind_of(data->dwFileAttributes, data->dwReserved0);
    return tree->name == 0 ? ALR_DISK_BAD_PATH : ALR_DISK_OK;
}

enum alr_disk_status alr_tree_next(struct alr_tree *tree)
{
    WIN32_FIND_DATAW data;
    bool found = false;
    bool first = false;
    if (tree->kind == ALR_TREE_FOLDER) {
        const enum alr_disk_status status = enter(tree, &data, &found);
        if (status != ALR_DISK_OK) {
            return status;
        }
        first = true;
    }
    if (tree->depth == 0) {
        tree->kind = ALR_TREE_NONE;
        return ALR_DISK_OK;
    }
    const struct alr_tree_level *level = &tree->levels[tree->depth - 1];
    tree->path[level->length] = '\0';
    if (!first) {
        found = level->handle != NULL && FindNextFileW(level->handle, &data);
    }
    while (found) {
        if (wcscmp(data.cFileName, L".") != 0 && wcscmp(data.cFileName, L"..") != 0) {
            return take(tree, level->length, &data);
        }
        found = FindNextFileW(level->handle, &data) != 0;
    }
    if (level->handle != NULL && GetLastError() != ERROR_NO_MORE_FILES) {
        return alr_windows_disk_reason(GetLastError());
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

/* Windows gives these names to devices in each folder, also with an extension: "NUL.txt". */
static bool is_device(const wchar_t *name)
{
    static const wchar_t *const devices[] = {L"CON", L"PRN", L"AUX", L"NUL", L"CONIN$", L"CONOUT$"};
    wchar_t base[DEVICE_CHARS];
    size_t length = wcscspn(name, L".");
    while (length > 0 && name[length - 1] == L' ') {
        length--;
    }
    if (length == 0 || length >= DEVICE_CHARS) {
        return false;
    }
    alr_copy(base, name, length * sizeof *base);
    base[length] = L'\0';
    for (size_t i = 0; i < sizeof devices / sizeof devices[0]; i++) {
        if (CompareStringOrdinal(base, -1, devices[i], -1, TRUE) == CSTR_EQUAL) {
            return true;
        }
    }
    /* COM1 to COM9 and LPT1 to LPT9. The small raised digits 1, 2 and 3 count too. */
    if (length != 4 || wcschr(L"123456789\x00B9\x00B2\x00B3", base[3]) == NULL) {
        return false;
    }
    return CompareStringOrdinal(base, 3, L"COM", 3, TRUE) == CSTR_EQUAL ||
           CompareStringOrdinal(base, 3, L"LPT", 3, TRUE) == CSTR_EQUAL;
}

/* True if Windows uses the name with no change. */
static bool name_is_correct(const wchar_t *name)
{
    const size_t length = wcslen(name);
    if (length == 0 || length >= MAX_PATH || name[length - 1] == L'.' || name[length - 1] == L' ') {
        return false; /* "." and ".." are here too. */
    }
    for (size_t i = 0; i < length; i++) {
        if (name[i] < L' ' || wcschr(L"<>:\"/\\|?*", name[i]) != NULL) {
            return false;
        }
    }
    return !is_device(name);
}

enum alr_disk_status alr_tree_child(const char *folder, const char *name, char path[ALR_MAX_FILE_PATH_BYTES],
                                    enum alr_tree_kind *kind)
{
    wchar_t wide_name[MAX_PATH];
    wchar_t wide[ALR_WINDOWS_PATH_CHARS];
    WIN32_FIND_DATAW data;
    const size_t length = strlen(folder);
    *kind = ALR_TREE_NONE;
    if (!alr_windows_wide(name, wide_name, MAX_PATH) || !name_is_correct(wide_name)) {
        return ALR_DISK_NAME;
    }
    if (length == 0 || length >= ALR_MAX_FILE_PATH_BYTES) {
        return ALR_DISK_BAD_PATH;
    }
    alr_copy(path, folder, length + 1);
    if (join(path, length, name) == 0) {
        return ALR_DISK_BAD_PATH;
    }
    const enum alr_disk_status status = alr_windows_disk_path(path, wide);
    if (status != ALR_DISK_OK) {
        return status;
    }
    HANDLE list = FindFirstFileExW(wide, FindExInfoBasic, &data, FindExSearchNameMatch, NULL, 0);
    if (list == INVALID_HANDLE_VALUE) {
        const DWORD error = GetLastError();
        return error == ERROR_FILE_NOT_FOUND ? ALR_DISK_OK : alr_windows_disk_reason(error);
    }
    (void)FindClose(list); /* It was only for reading. */
    *kind = kind_of(data.dwFileAttributes, data.dwReserved0);
    if (*kind == ALR_TREE_LINK) {
        return ALR_DISK_LINK;
    }
    /* Without this check, "a" and "A" of a Linux folder become one file. A short name such as "PROGRA~1" is
     * also another name of an entry. */
    return wcscmp(data.cFileName, wide_name) == 0 ? ALR_DISK_OK : ALR_DISK_OTHER_CASE;
}

enum alr_disk_status alr_tree_make_folder(const char *path, uint32_t mode, bool *made)
{
    wchar_t wide[ALR_WINDOWS_PATH_CHARS];
    (void)mode; /* Windows has no such permissions. The access list comes from the folder above. */
    *made = false;
    enum alr_disk_status status = alr_windows_disk_path(path, wide);
    if (status != ALR_DISK_OK) {
        return status;
    }
    const DWORD attributes = GetFileAttributesW(wide);
    if (attributes != INVALID_FILE_ATTRIBUTES) {
        return (attributes & FILE_ATTRIBUTE_DIRECTORY) != 0 ? ALR_DISK_OK : ALR_DISK_NOT_FOLDER;
    }
    const size_t length = wcslen(wide);
    if (length > 0 && wide[length - 1] == L'\\') {
        wide[length - 1] = L'\0';
    }
    status = alr_windows_create_folders(wide);
    if (status != ALR_DISK_OK) {
        return status;
    }
    *made = CreateDirectoryW(wide, NULL) != 0;
    return *made ? ALR_DISK_OK : alr_windows_disk_reason(GetLastError());
}

enum alr_disk_status alr_tree_finish_folder(const char *path, uint32_t mode)
{
    (void)path;
    (void)mode;
    return ALR_DISK_OK;
}
