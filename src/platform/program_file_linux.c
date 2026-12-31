#include "platform/program_file.h"

#include <assert.h>
#include <errno.h>
#include <fcntl.h>
#include <stdio.h>
#include <string.h>
#include <sys/stat.h>
#include <unistd.h>

#include "common/limits.h"
#include "platform/copy.h"

enum { PROGRAM_MODE = 0755, SCRIPT_MODE = 0644 };

static struct {
    char installed[ALR_MAX_PATH_BYTES];
    char script[ALR_MAX_PATH_BYTES];
    char new_files[ALR_NEW_FILES][ALR_MAX_PATH_BYTES];
    char old_file[ALR_MAX_PATH_BYTES];
    int output;
    enum alr_new_file writes;
} files = {.output = -1};

static bool set_path(char *path, const char *start, const char *end)
{
    const int length = snprintf(path, ALR_MAX_PATH_BYTES, "%s%s", start, end);
    return length > 0 && (size_t)length < ALR_MAX_PATH_BYTES;
}

bool alr_program_file_start(void)
{
    const ssize_t length = readlink("/proc/self/exe", files.installed, sizeof files.installed);
    if (length <= 0 || (size_t)length >= sizeof files.installed) {
        files.installed[0] = '\0';
        return false;
    }
    files.installed[length] = '\0';
    return alr_copy_source("setup.sh", files.script, sizeof files.script) &&
           set_path(files.new_files[ALR_NEW_PROGRAM], files.installed, ".update") &&
           set_path(files.new_files[ALR_NEW_SCRIPT], files.script, ".update") &&
           set_path(files.old_file, files.installed, ".old") &&
           access(files.installed, X_OK) == 0; /* A deleted program has another text here. */
}

const char *alr_program_file_installed(void)
{
    return files.installed;
}

const char *alr_program_file_new(enum alr_new_file file)
{
    return files.new_files[file];
}

const char *alr_program_file_system(void)
{
#if defined(__aarch64__)
    return "linux-arm64";
#else
    return "linux-x64";
#endif
}

bool alr_program_file_open(enum alr_new_file file)
{
    assert(files.output == -1);
    (void)unlink(files.new_files[file]); /* A missing file is normal. If it stays, the next line fails. */
    files.writes = file;
    files.output = open(files.new_files[file], O_WRONLY | O_CREAT | O_EXCL | O_CLOEXEC, S_IRUSR | S_IWUSR);
    return files.output != -1;
}

bool alr_program_file_write(const uint8_t *data, size_t size)
{
    size_t done = 0;
    while (done < size) {
        const ssize_t part = write(files.output, data + done, size - done);
        if (part < 0 && errno != EINTR) {
            return false;
        }
        done += part > 0 ? (size_t)part : 0;
    }
    return true;
}

bool alr_program_file_close(void)
{
    /* The mode of open depends on the umask. */
    const bool good = fchmod(files.output, files.writes == ALR_NEW_PROGRAM ? PROGRAM_MODE : SCRIPT_MODE) == 0 && fsync(files.output) == 0;
    const bool closed = close(files.output) == 0;
    files.output = -1;
    return good && closed;
}

void alr_program_file_discard(void)
{
    if (files.output != -1) {
        (void)close(files.output); /* The file is deleted now. */
        files.output = -1;
    }
    for (size_t i = 0; i < ALR_NEW_FILES; i++) {
        (void)unlink(files.new_files[i]); /* A missing file is normal. If it stays, the next open deletes it. */
    }
}

/* A power failure must not lose the new name. */
static bool save_folder(void)
{
    char folder[ALR_MAX_PATH_BYTES];
    (void)snprintf(folder, sizeof folder, "%s", files.installed); /* The two buffers have the same size. */
    char *end = strrchr(folder, '/');
    if (end == NULL) {
        return false;
    }
    end[1] = '\0';
    const int descriptor = open(folder, O_RDONLY | O_DIRECTORY | O_CLOEXEC);
    if (descriptor == -1) {
        return false;
    }
    const bool good = fsync(descriptor) == 0;
    (void)close(descriptor); /* It was only for reading. */
    return good;
}

/* The second name keeps the old program. So a program is at the installed path at each moment. */
bool alr_program_file_replace(void)
{
    if (unlink(files.old_file) != 0 && errno != ENOENT) {
        return false;
    }
    if (link(files.installed, files.old_file) != 0) {
        return false;
    }
    if (rename(files.new_files[ALR_NEW_PROGRAM], files.installed) != 0) {
        (void)unlink(files.old_file); /* The installed program did not change. */
        return false;
    }
    (void)save_folder(); /* After a power failure, the old or the new program is there. Both are complete. */
    return true;
}

bool alr_program_file_restore(void)
{
    const bool good = rename(files.old_file, files.installed) == 0;
    (void)save_folder(); /* As above. */
    return good;
}

void alr_program_file_keep(void)
{
    (void)unlink(files.old_file); /* If it stays, the next update deletes it. */
}

bool alr_program_file_replace_script(void)
{
    if (access(files.script, F_OK) != 0) {
        alr_program_file_discard();
        return true;
    }
    return rename(files.new_files[ALR_NEW_SCRIPT], files.script) == 0;
}
