#include "platform/program_file.h"

#include <assert.h>
#include <limits.h>
#include <string.h>
#include <wchar.h>

#include "platform/copy.h"
#include "platform/platform.h"
#include "platform/windows_common.h"

enum { RETRY_MS = 50 };

static struct {
    wchar_t installed[ALR_MAX_PATH_BYTES];
    wchar_t script[ALR_MAX_PATH_BYTES];
    wchar_t new_files[ALR_NEW_FILES][ALR_MAX_PATH_BYTES];
    wchar_t old_file[ALR_MAX_PATH_BYTES];
    char installed_text[ALR_MAX_PATH_BYTES];
    char new_texts[ALR_NEW_FILES][ALR_MAX_PATH_BYTES];
    HANDLE output;
} files = {.output = INVALID_HANDLE_VALUE};

/* The path of the program without ".exe", then <end>. */
static bool set_path(wchar_t *path, const wchar_t *end)
{
    const size_t length = wcslen(files.installed);
    return length > 4 && length < INT_MAX && _wcsicmp(files.installed + length - 4, L".exe") == 0 &&
           swprintf(path, ALR_MAX_PATH_BYTES, L"%.*ls%ls", (int)length - 4, files.installed, end) > 0;
}

/* A name that no old file has. setup.ps1 deletes files with this form too. */
static bool new_old_name(void)
{
    wchar_t end[ALR_MAX_ADDRESS_BYTES];
    return swprintf(end, ALR_MAX_ADDRESS_BYTES, L".old-%lu-%llu.exe", GetCurrentProcessId(), GetTickCount64()) > 0 &&
           set_path(files.old_file, end);
}

/* A file that a process still uses stays. */
static void delete_old_files(void)
{
    wchar_t pattern[ALR_MAX_PATH_BYTES];
    wchar_t path[ALR_MAX_PATH_BYTES];
    WIN32_FIND_DATAW found;
    const wchar_t *name = wcsrchr(files.installed, L'\\');
    if (name == NULL || !set_path(pattern, L".old-*.exe")) {
        return;
    }
    const int folder = (int)(name - files.installed);
    HANDLE search = FindFirstFileW(pattern, &found);
    if (search == INVALID_HANDLE_VALUE) {
        return;
    }
    do {
        if (swprintf(path, ALR_MAX_PATH_BYTES, L"%.*ls\\%ls", folder, files.installed, found.cFileName) > 0) {
            (void)DeleteFileW(path); /* The next Target Tool tries it again. */
        }
    } while (FindNextFileW(search, &found));
    (void)FindClose(search); /* It was only for reading. */
}

static bool set_script_paths(void)
{
    char script[ALR_MAX_PATH_BYTES];
    char *text = files.new_texts[ALR_NEW_SCRIPT];
    return alr_copy_source("setup.ps1", script, sizeof script) &&
           alr_copy_source("setup.update.ps1", text, ALR_MAX_PATH_BYTES) &&
           alr_windows_wide(script, files.script, ALR_MAX_PATH_BYTES) &&
           alr_windows_wide(text, files.new_files[ALR_NEW_SCRIPT], ALR_MAX_PATH_BYTES);
}

bool alr_program_file_start(void)
{
    const DWORD length = GetModuleFileNameW(NULL, files.installed, ALR_MAX_PATH_BYTES);
    if (length == 0 || length >= ALR_MAX_PATH_BYTES || !set_script_paths() ||
        !set_path(files.new_files[ALR_NEW_PROGRAM], L".update.exe") ||
        !alr_windows_narrow(files.installed, files.installed_text, sizeof files.installed_text) ||
        !alr_windows_narrow(files.new_files[ALR_NEW_PROGRAM], files.new_texts[ALR_NEW_PROGRAM], ALR_MAX_PATH_BYTES)) {
        files.installed_text[0] = '\0';
        return false;
    }
    delete_old_files();
    return true;
}

const char *alr_program_file_installed(void)
{
    return files.installed_text;
}

const char *alr_program_file_new(enum alr_new_file file)
{
    return files.new_texts[file];
}

const char *alr_program_file_system(void)
{
    return "windows-x64";
}

bool alr_program_file_open(enum alr_new_file file)
{
    assert(files.output == INVALID_HANDLE_VALUE);
    (void)DeleteFileW(files.new_files[file]); /* A missing file is normal. If it stays, the next line fails. */
    files.output = CreateFileW(files.new_files[file], GENERIC_WRITE, 0, NULL, CREATE_NEW, FILE_ATTRIBUTE_NORMAL, NULL);
    return files.output != INVALID_HANDLE_VALUE;
}

bool alr_program_file_write(const uint8_t *data, size_t size)
{
    DWORD done = 0;
    assert(size <= ALR_BLOCK_BYTES);
    return WriteFile(files.output, data, (DWORD)size, &done, NULL) && done == size;
}

bool alr_program_file_close(void)
{
    const bool good = FlushFileBuffers(files.output) != 0;
    const bool closed = CloseHandle(files.output) != 0;
    files.output = INVALID_HANDLE_VALUE;
    return good && closed;
}

void alr_program_file_discard(void)
{
    if (files.output != INVALID_HANDLE_VALUE) {
        (void)CloseHandle(files.output); /* The file is deleted now. */
        files.output = INVALID_HANDLE_VALUE;
    }
    for (size_t i = 0; i < ALR_NEW_FILES; i++) {
        (void)DeleteFileW(files.new_files[i]); /* A missing file is normal. If it stays, the next open deletes it. */
    }
}

/* A virus scanner can use a new file for a short time. */
static bool move(const wchar_t *from, const wchar_t *to)
{
    const ULONGLONG end = GetTickCount64() + ALR_REPLACE_MS;
    while (!MoveFileExW(from, to, MOVEFILE_WRITE_THROUGH)) {
        if (GetTickCount64() >= end) {
            return false;
        }
        Sleep(RETRY_MS);
    }
    return true;
}

bool alr_program_file_replace(void)
{
    if (!new_old_name() || !move(files.installed, files.old_file)) {
        return false;
    }
    if (!move(files.new_files[ALR_NEW_PROGRAM], files.installed)) {
        (void)move(files.old_file, files.installed); /* The caller finds a missing program at the next start. */
        return false;
    }
    return true;
}

bool alr_program_file_restore(void)
{
    /* The new program can be in use for a moment after its end. It gets the place of the new file again. */
    if (!move(files.installed, files.new_files[ALR_NEW_PROGRAM])) {
        return false;
    }
    const bool good = move(files.old_file, files.installed);
    alr_program_file_discard();
    return good;
}

void alr_program_file_keep(void)
{
    /* This process runs the old program, so the next Target Tool deletes the file. */
}

bool alr_program_file_replace_script(void)
{
    if (GetFileAttributesW(files.script) == INVALID_FILE_ATTRIBUTES) {
        alr_program_file_discard();
        return true;
    }
    return MoveFileExW(files.new_files[ALR_NEW_SCRIPT], files.script,
                       MOVEFILE_REPLACE_EXISTING | MOVEFILE_WRITE_THROUGH) != 0;
}
