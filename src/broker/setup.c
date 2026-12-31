#include "broker/setup.h"

#include <assert.h>
#include <inttypes.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "common/program.h"
#include "common/safe_text.h"
#include "common/setup_options.h"
#include "platform/copy.h"
#include "platform/disk.h"
#include "platform/files.h"
#include "platform/records.h"
#include "platform/terminal.h"
#include "platform/terminal_run.h"

/* The kit goes through the standard input of ssh as one tar archive, because each Linux system has tar. scp
 * would need one more login to make a private folder first. The format is ustar of POSIX. */
enum {
    TAR_BLOCK = 512,
    TAR_NAME_BYTES = 100,
    TAR_MODE = 100,
    TAR_OWNER = 108,
    TAR_GROUP = 116,
    TAR_SIZE = 124,
    TAR_TIME = 136,
    TAR_SUM = 148,
    TAR_TYPE = 156,
    TAR_MAGIC = 257,
    TAR_END_BLOCKS = 2
};

enum {
    COPY_BYTES = 16384,
    COMMAND_BYTES = 1024,
    LINE_BYTES = 256,
    TEXT_BYTES = 1024,
    NUMBER_BYTES = 12,
    MAX_SSH_ARGUMENTS = 24,
    SSH_FAILED = 255,
    SETTING_BYTES = 4096,
    SHOWN_BYTES = 256
};

/* The setup script needs no other file of the kit. */
static const char *const kit_files[][2] = {
    {NULL, "setup.sh"},
    {"linux-x64", "alr-target"},
    {"linux-arm64", "alr-target"},
};

enum { KIT_FILES = sizeof kit_files / sizeof kit_files[0] };

struct setup {
    struct alr_setup_options options;
    char folder[LINE_BYTES]; /* On the Target. */
    char last_error[LINE_BYTES];
    char text[TEXT_BYTES]; /* Why it did not work. */
};

static bool write_header(FILE *archive, const char *name, uint64_t size)
{
    char block[TAR_BLOCK] = {0};
    unsigned int sum = 0;
    /* Numbers are octal text. All texts fit: a program is much smaller than the limit of 8 GB. */
    (void)snprintf(block, TAR_NAME_BYTES, "%s", name);
    (void)snprintf(block + TAR_MODE, TAR_OWNER - TAR_MODE, "%07o", 0600U);
    (void)snprintf(block + TAR_OWNER, TAR_GROUP - TAR_OWNER, "%07o", 0U);
    (void)snprintf(block + TAR_GROUP, TAR_SIZE - TAR_GROUP, "%07o", 0U);
    (void)snprintf(block + TAR_SIZE, TAR_TIME - TAR_SIZE, "%011" PRIo64, size);
    (void)snprintf(block + TAR_TIME, TAR_SUM - TAR_TIME, "%011o", 0U);
    (void)snprintf(block + TAR_MAGIC, TAR_BLOCK - TAR_MAGIC, "ustar");
    block[TAR_MAGIC + 6] = '0';
    block[TAR_MAGIC + 7] = '0';
    block[TAR_TYPE] = '0';
    /* The sum counts its own field as spaces. */
    for (size_t i = TAR_SUM; i < TAR_TYPE; i++) {
        block[i] = ' ';
    }
    for (size_t i = 0; i < TAR_BLOCK; i++) {
        sum += (unsigned char)block[i];
    }
    /* A text that is too long is cut. */
    (void)snprintf(block + TAR_SUM, TAR_TYPE - TAR_SUM - 1, "%06o", sum);
    return fwrite(block, 1, TAR_BLOCK, archive) == TAR_BLOCK;
}

static bool write_content(FILE *archive, struct alr_disk_file *file)
{
    static uint8_t data[COPY_BYTES];
    static const uint8_t zeros[TAR_BLOCK] = {0};
    uint64_t total = 0;
    size_t done = 1;
    while (done > 0) {
        if (alr_disk_read(file, data, sizeof data, &done) != ALR_DISK_OK || fwrite(data, 1, done, archive) != done) {
            return false;
        }
        total += done;
    }
    const size_t rest = (size_t)((TAR_BLOCK - total % TAR_BLOCK) % TAR_BLOCK);
    return total == file->stamp.size && fwrite(zeros, 1, rest, archive) == rest;
}

/* A kit can have the program for only one processor. The setup script then reports a missing one. */
static bool add_file(FILE *archive, const char *kit, const char *const names[2])
{
    char folder[ALR_MAX_PATH_BYTES];
    char path[ALR_MAX_PATH_BYTES];
    char name[TAR_NAME_BYTES];
    struct alr_disk_file file = {0};
    if (!alr_path_join(kit, names[0] == NULL ? "." : names[0], folder, sizeof folder) ||
        !alr_path_join(folder, names[1], path, sizeof path)) {
        return false;
    }
    const enum alr_disk_status status = alr_disk_open(path, &file);
    if (status == ALR_DISK_MISSING && names[0] != NULL) {
        return true;
    }
    /* The names in the table always fit. */
    (void)snprintf(name, sizeof name, "%s%s%s", names[0] == NULL ? "" : names[0], names[0] == NULL ? "" : "/",
                   names[1]);
    const bool added =
        status == ALR_DISK_OK && write_header(archive, name, file.stamp.size) && write_content(archive, &file);
    alr_disk_close(&file);
    return added;
}

static bool write_archive(FILE *archive)
{
    static const char end[TAR_BLOCK * TAR_END_BLOCKS] = {0};
    char kit[ALR_MAX_PATH_BYTES];
    bool complete = alr_copy_source("kit", kit, sizeof kit);
    for (size_t i = 0; complete && i < KIT_FILES; i++) {
        complete = add_file(archive, kit, kit_files[i]);
    }
    return complete && fwrite(end, 1, sizeof end, archive) == sizeof end && fflush(archive) == 0;
}

/* Runs ssh in the terminal of the person. <mode> is "-tt" or "-T" for a terminal on the Target or none. "-G" only
 * prints the settings and connects to nothing. <command>, <input> and <output> can be NULL. */
static bool run_ssh(struct setup *setup, const char *mode, const char *command, FILE *input, FILE *output, int *code)
{
    char port[NUMBER_BYTES];
    const char *arguments[MAX_SSH_ARGUMENTS] = {
        "ssh", mode,
        /* These have priority over the settings of the person. Only the person can accept a new host key. */
        "-o", "StrictHostKeyChecking=ask", "-o", "BatchMode=no", "-o", "ConnectTimeout=20",
        "-o", "RemoteCommand=none", "-o", "ClearAllForwardings=yes"};
    size_t count = 12;
    if (setup->options.config != NULL) {
        arguments[count++] = "-F";
        arguments[count++] = setup->options.config;
    }
    if (setup->options.ssh_port != 0) {
        (void)snprintf(port, sizeof port, "%" PRIu32, setup->options.ssh_port); /* It always fits. */
        arguments[count++] = "-p";
        arguments[count++] = port;
    }
    arguments[count++] = setup->options.destination;
    if (command != NULL) {
        arguments[count++] = command;
    }
    assert(count < MAX_SSH_ARGUMENTS); /* NULL is after the last one. */
    const struct alr_terminal_run run = {.arguments = arguments,
                                         .input = input,
                                         .output = output,
                                         .last_error = setup->last_error,
                                         .last_error_size = sizeof setup->last_error};
    const bool started = alr_terminal_run(&run, code);
    setup->last_error[strcspn(setup->last_error, "\n")] = '\0';
    if (!started) {
        /* A text that is too long is cut. */
        (void)snprintf(setup->text, sizeof setup->text, "The program ssh cannot start.");
    }
    return started;
}

static bool failed(struct setup *setup, const char *text)
{
    /* A text that is too long is cut. */
    (void)snprintf(setup->text, sizeof setup->text, "%s%s%s", text,
                   setup->last_error[0] == '\0' ? "" : " The last message of ssh: ", setup->last_error);
    alr_safe_text(setup->text, ALR_SAFE_SENTENCE); /* The message can come from the Target. */
    return false;
}

/* Shows one setting of ssh. The file with the settings can come from another person, so its text must not change the
 * terminal. */
static void show_setting(const char *label, const char *value)
{
    char text[SHOWN_BYTES];
    size_t used = 0;
    for (; value[used] != '\0' && value[used] != '\n' && value[used] != '\r' && used < sizeof text - 1; used++) {
        text[used] = '?';
        if (value[used] >= ' ' && value[used] <= '~') {
            text[used] = value[used];
        }
    }
    text[used] = '\0';
    alr_terminal_tell("  ");
    alr_terminal_tell(label);
    alr_terminal_tell(text);
    alr_terminal_tell(used == sizeof text - 1 ? "...\n" : "\n");
}

/* Each setting that decides which PC gets the password, and who can say that its key is correct. */
static void show_settings(FILE *settings)
{
    static const char *const shown[][2] = {
        {"hostname ", "Address:                    "},
        {"port ", "Port:                       "},
        {"user ", "User:                       "},
        {"hostkeyalias ", "Name for the key of the PC: "},
        {"userknownhostsfile ", "Files with known keys:      "},
        {"globalknownhostsfile ", "Files with known keys:      "},
        {"knownhostscommand ", "Program with known keys:    "},
        {"proxycommand ", "Program for the connection: "},
        {"proxyjump ", "PC between this one and it: "},
    };
    static char line[SETTING_BYTES];
    bool line_start = true;
    while (fgets(line, (int)sizeof line, settings) != NULL) {
        for (size_t i = 0; line_start && i < sizeof shown / sizeof shown[0]; i++) {
            const size_t length = strlen(shown[i][0]);
            if (strncmp(line, shown[i][0], length) == 0) {
                show_setting(shown[i][1], line + length);
            }
        }
        line_start = strchr(line, '\n') != NULL; /* The rest of a long line is not a setting. */
    }
}

/* The settings can select another PC than the name in the command, and a key file that already accepts it. Then ssh
 * asks no question. So the person must see them before the first password. */
static bool check_settings(struct setup *setup)
{
    int code = 0;
    FILE *settings = tmpfile();
    if (settings == NULL) {
        return failed(setup, "The settings of ssh cannot be read.");
    }
    bool good = run_ssh(setup, "-G", NULL, NULL, settings, &code);
    if (good && (code != 0 || fseek(settings, 0, SEEK_SET) != 0)) {
        good = failed(setup, "The settings of ssh cannot be read.");
    }
    if (good) {
        alr_terminal_tell("ssh uses these settings:\n");
        show_settings(settings);
        alr_terminal_tell("If one of them is not correct, press Ctrl+C now and type no password.\n\n");
    }
    (void)fclose(settings); /* The system deletes the file. */
    return good;
}

/* The commands work in each login shell, so sh gets them in single quotes. They have no double quote, because
 * alr_terminal_run does not permit it. */
static bool copy_kit(struct setup *setup)
{
    char command[COMMAND_BYTES];
    char text[LINE_BYTES + LINE_BYTES];
    int code = 0;
    /* mkdir fails if another user already made the folder. */
    (void)snprintf(command, sizeof command,
                   "sh -c 'umask 077; mkdir %s || exit 1; tar -xmf - -C %s && exit 0; rm -r %s; exit 1'",
                   setup->folder, setup->folder, setup->folder);
    FILE *archive = tmpfile();
    if (archive == NULL || !write_archive(archive)) {
        if (archive != NULL) {
            (void)fclose(archive); /* The system deletes the file. */
        }
        /* A text that is too long is cut. */
        (void)snprintf(setup->text, sizeof setup->text, "The files of the Setup Kit cannot be read.");
        return false;
    }
    const bool started = run_ssh(setup, "-T", command, archive, NULL, &code);
    (void)fclose(archive); /* The program ended. The system deletes the file. */
    if (!started || code == 0) {
        return started;
    }
    if (code == SSH_FAILED) {
        /* A text that is too long is cut. */
        (void)snprintf(text, sizeof text, "SSH cannot connect or log in to %s.", setup->options.destination);
        return failed(setup, text);
    }
    return failed(setup, "The Setup Kit cannot be copied to the Target.");
}

static bool run_kit(struct setup *setup)
{
    char command[COMMAND_BYTES];
    char port[LINE_BYTES] = "";
    char user[LINE_BYTES] = "";
    int code = 0;
    if (setup->options.port != 0) {
        (void)snprintf(port, sizeof port, " --port %" PRIu32, setup->options.port); /* It always fits. */
    }
    if (setup->options.user != NULL) {
        (void)snprintf(user, sizeof user, " --user %s", setup->options.user); /* Its length was checked. */
    }
    /* The script removes the folder also if the person stops it or closes the window. */
    (void)snprintf(command, sizeof command,
                   "sh -c 'd=%s; clean() { rm -r $d; }; trap clean EXIT; trap exit HUP INT TERM; "
                   "sh $d/setup.sh%s%s'",
                   setup->folder, port, user);
    if (!run_ssh(setup, "-tt", command, NULL, NULL, &code)) {
        return false;
    }
    if (code == SSH_FAILED) {
        return failed(setup, "The SSH connection stopped before the setup was complete.");
    }
    setup->last_error[0] = '\0'; /* It is only "Connection closed". */
    return code == 0 || failed(setup, "The setup script on the Target reported an error. The person can read it in "
                                      "the terminal window.");
}

static bool set_up(struct setup *setup)
{
    char time[ALR_TIME_BYTES];
    size_t used = 0;
    if (!alr_record_time(time, sizeof time)) {
        return failed(setup, "The clock cannot be read.");
    }
    const int length =
        snprintf(setup->folder, sizeof setup->folder, "/tmp/alr-setup-%" PRIu32 "-", alr_record_process());
    assert(length > 0);
    used = (size_t)length;
    for (size_t i = 0; time[i] != '\0'; i++) {
        if (time[i] >= '0' && time[i] <= '9') {
            setup->folder[used] = time[i];
            used++;
        }
    }
    setup->folder[used] = '\0';
    alr_terminal_tell("alr installs the Target Tool on ");
    alr_terminal_tell(setup->options.destination);
    alr_terminal_tell(" through SSH.\nThe AI agent cannot see what you type here.\n\n"
                      "If SSH does not know this PC, it shows the fingerprint of its key. Compare it with the\n"
                      "fingerprint on the PC before you type yes.\n"
                      "If you have no SSH key for this PC, SSH asks for the password of your account there two\n"
                      "times: for the copy and for the setup.\n\n");
    if (!check_settings(setup)) {
        return false;
    }
    alr_terminal_tell("1 of 2: copy the Setup Kit\n");
    if (!copy_kit(setup)) {
        return false;
    }
    alr_terminal_tell("\n2 of 2: run the setup\n");
    return run_kit(setup);
}

int alr_setup_run(const struct alr_arguments *arguments, bool window)
{
    static struct setup setup;
    if (!alr_setup_options_read(arguments, &setup.options)) {
        return alr_program_usage("alr-broker setup, with the arguments of alr setup");
    }
    if (!alr_terminal_open()) {
        return alr_program_error("A person must run this command in a terminal.");
    }
    const bool complete = set_up(&setup);
    if (!complete && window) {
        char enter[2];
        alr_terminal_tell("\n");
        alr_terminal_tell(setup.text);
        /* The answer has no meaning. The person can read the text before the window closes. */
        (void)alr_terminal_ask("\nPress Enter to close this window.", enter, sizeof enter);
    }
    alr_terminal_close();
    return complete ? EXIT_SUCCESS : alr_program_error(setup.text);
}
