#include <stdio.h>
#include <string.h>

#include "cli/commands.h"
#include "cli/output.h"
#include "common/limits.h"
#include "common/program.h"
#include "platform/copy.h"

/* Makes the Setup Kit: one folder for all systems. Its files are in the folder "kit" beside this program,
 * so no internet is necessary. */

struct kit_file {
    const char *folder; /* NULL: the file is directly in the Setup Kit. */
    const char *name;
};

static const struct kit_file files[] = {
    {NULL, "setup.ps1"},
    {NULL, "setup.sh"},
    {"windows-x64", "alr-target.exe"},
    {"linux-x64", "alr-target"},
    {"linux-arm64", "alr-target"},
};

enum { FILES = sizeof files / sizeof files[0] };

static bool file_path(const char *kit, const struct kit_file *file, char *path, size_t size)
{
    char folder[ALR_MAX_PATH_BYTES];
    if (file->folder == NULL) {
        return alr_path_join(kit, file->name, path, size);
    }
    return alr_path_join(kit, file->folder, folder, sizeof folder) &&
           alr_path_join(folder, file->name, path, size);
}

static enum alr_file_status copy(const char *source, const char *kit, const struct kit_file *file)
{
    char from[ALR_MAX_PATH_BYTES];
    char to[ALR_MAX_PATH_BYTES];
    char folder[ALR_MAX_PATH_BYTES];
    if (!file_path(source, file, from, sizeof from) || !file_path(kit, file, to, sizeof to) ||
        !alr_path_join(kit, file->folder == NULL ? "." : file->folder, folder, sizeof folder)) {
        return ALR_FILE_FAILED;
    }
    /* No empty folder for a system that has no program here. */
    if (!alr_copy_exists(from)) {
        return ALR_FILE_MISSING;
    }
    return alr_copy_folder(folder) ? alr_copy_file(from, to) : ALR_FILE_FAILED;
}

/* False if stderr cannot be used. */
static bool tell_missing(const char *name)
{
    char text[ALR_MAX_RESULT_TEXT_BYTES];
    (void)snprintf(text, sizeof text, "note: The Setup Kit has no %s.\n", name); /* It always fits. */
    return alr_output_write(ALR_OUTPUT_STDERR, (const uint8_t *)text, strlen(text));
}

static int copy_files(const char *source, const char *kit)
{
    uint64_t copied = 0;
    for (size_t i = 0; i < FILES; i++) {
        char name[ALR_MAX_ADDRESS_BYTES];
        char text[ALR_MAX_RESULT_TEXT_BYTES];
        /* Both texts always fit. */
        (void)snprintf(name, sizeof name, "%s%s%s", files[i].folder == NULL ? "" : files[i].folder,
                       files[i].folder == NULL ? "" : "/", files[i].name);
        const enum alr_file_status status = copy(source, kit, &files[i]);
        if (status == ALR_FILE_FAILED) {
            /* A text that is too long is cut. */
            (void)snprintf(text, sizeof text, "The file %s cannot be copied to the Setup Kit.", name);
            return alr_program_error(text);
        }
        if (status == ALR_FILE_MISSING && !tell_missing(name)) {
            return ALR_EXIT_ERROR;
        }
        copied += status == ALR_FILE_OK ? 1U : 0U;
    }
    alr_output_data_text("folder", kit);
    alr_output_data_number("files", copied);
    return 0;
}

int alr_command_kit(const struct alr_arguments *arguments)
{
    char source[ALR_MAX_PATH_BYTES];
    char text[ALR_MAX_PATH_BYTES + ALR_MAX_RESULT_TEXT_BYTES];
    if (arguments->count != 1 || arguments->values[0][0] == '\0') {
        return ALR_EXIT_USAGE;
    }
    const char *kit = arguments->values[0];
    if (!alr_copy_source("kit", source, sizeof source) || !alr_copy_exists(source)) {
        return alr_program_error(
            "The files of the Setup Kit are missing beside the program alr. Install alr again.");
    }
    const int code = copy_files(source, kit);
    if (code != 0) {
        return code;
    }
    /* A path that was copied fits. */
    (void)snprintf(text, sizeof text,
                   "The Setup Kit is in %s\n"
                   "Take the folder to the new Target. A person runs one of these commands in it, one time:\n"
                   "  Windows, in PowerShell as administrator: powershell -ExecutionPolicy Bypass -File setup.ps1\n"
                   "  Linux: sudo sh setup.sh\n",
                   kit);
    return alr_output_text(text);
}
