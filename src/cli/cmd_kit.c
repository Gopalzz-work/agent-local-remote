#include <stdio.h>
#include <stdlib.h>

#include "cli/commands.h"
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

int alr_command_kit(const struct alr_arguments *arguments)
{
    char source[ALR_MAX_PATH_BYTES];
    if (arguments->count != 1 || arguments->values[0][0] == '\0') {
        return ALR_EXIT_USAGE;
    }
    const char *kit = arguments->values[0];
    if (!alr_copy_source("kit", source, sizeof source) || !alr_copy_exists(source)) {
        return alr_program_error(
            "The files of the Setup Kit are missing beside the program alr. Install alr again.");
    }
    for (size_t i = 0; i < FILES; i++) {
        const char *folder = files[i].folder == NULL ? "" : files[i].folder;
        const char *separator = files[i].folder == NULL ? "" : "/";
        const enum alr_file_status status = copy(source, kit, &files[i]);
        /* The exit code reports the error, also when stderr is closed. */
        if (status == ALR_FILE_MISSING) {
            (void)fprintf(stderr, "note: The Setup Kit has no %s%s%s.\n", folder, separator, files[i].name);
        } else if (status != ALR_FILE_OK) {
            (void)fprintf(stderr, "error: The file %s%s%s cannot be copied to the Setup Kit.\n", folder, separator,
                          files[i].name);
            return ALR_EXIT_ERROR;
        }
    }
    const int printed =
        printf("The Setup Kit is in %s\n"
               "Take the folder to the new Target. A person runs one of these commands in it, one time:\n"
               "  Windows: powershell -ExecutionPolicy Bypass -File setup.ps1\n"
               "  Linux:   sudo sh setup.sh\n",
               kit);
    return printed > 0 && fflush(stdout) == 0 ? EXIT_SUCCESS : ALR_EXIT_ERROR;
}
