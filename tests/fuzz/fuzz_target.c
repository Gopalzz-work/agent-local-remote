/* The full Target Tool: the packet reader, the login with the password, and the arguments and data of each operation.
 * Only TLS, the network and the start of programs are replaced. The operations on files run here, and not in the process
 * "alr-target files" (files.c). An unknown key must never get access. */

#include <stdio.h>
#include <string.h>
#include <sys/stat.h>
#include <unistd.h>

#include "access/identity.h"
#include "access/login.h"
#include "common/bytes.h"
#include "common/fields.h"
#include "link/secure.h"
#include "packets.h"
#include "secrets.h"
#include "target/holder.h"
#include "target/job_output.h"
#include "target/server.h"

enum kind {
    CONNECT,      /* The first byte (network.h). */
    BYTES,        /* Bytes with no change. */
    PACKET,       /* See packets.h. */
    REQUEST,      /* Operation (2), arguments. */
    DATA,         /* Channel (1), content. */
    END,
    CANCEL,
    CLOSE,
    STUCK,        /* The Controller stops or starts to read. */
    TIME,         /* In units of 250 ms. */
    LOGIN_ASK,    /* The correct first message of a login. */
    LOGIN_ANSWER, /* The correct answer to the challenge. The data changes it: pairs of position and value. */
    LOGIN_BYTES,  /* A login message: kind (1), text. */
    KINDS
};

enum { TIME_UNIT_MS = 250, PATH_BYTES = 256, UNKNOWN_KEY = 3, KNOWN_KEYS = 2 };

int LLVMFuzzerInitialize(const int *argc, char ***argv);
int LLVMFuzzerTestOneInput(const uint8_t *data, size_t size);

static struct alr_verifier verifier;
static struct alr_login login; /* Of the last LOGIN_ASK. */
static char state[PATH_BYTES];

static void make_job(const char *root)
{
    static const char text[] = "one\ntwo\n";
    char folder[PATH_BYTES];
    uint8_t bytes[PATH_BYTES];
    uint8_t id[ALR_TLS_KEY_ID_BYTES];
    fuzz_path(folder, sizeof folder, root, "state/jobs/7");
    fuzz_require(alr_folder_create(folder), "The folder of the Job cannot be made.");
    struct alr_saved_writer writer = {.folder = folder};
    alr_saved_add(&writer, 1, (const uint8_t *)text, sizeof text - 1);
    alr_saved_add(&writer, 2, (const uint8_t *)text, sizeof text - 1);
    alr_saved_close(&writer);
    struct alr_fields info = {.data = bytes, .size = sizeof bytes};
    fuzz_key(1, id);
    alr_fields_put(&info, ALR_HOLDER_CONTROLLER_ID, id, sizeof id);
    alr_fields_put_text(&info, ALR_HOLDER_CONTROLLER_NAME, "pc");
    alr_fields_put_text(&info, ALR_HOLDER_COMMAND, "make");
    alr_fields_put_number(&info, ALR_HOLDER_START_TIME, 1);
    fuzz_file(folder, ALR_HOLDER_INFO_FILE, info.data, info.used);
    struct alr_fields result = {.data = bytes, .size = sizeof bytes};
    alr_fields_put_number(&result, ALR_HOLDER_END_TIME, 2);
    alr_fields_put_number(&result, ALR_HOLDER_POSITION, writer.position);
    fuzz_file(folder, ALR_HOLDER_RESULT_FILE, result.data, result.used);
}

static void prepare(const char *root)
{
    fuzz_path(state, sizeof state, root, "state");
    fuzz_make_keys(&verifier);
    make_job(root);
}

static void add_key(char *text, size_t size, uint8_t number)
{
    uint8_t id[ALR_TLS_KEY_ID_BYTES];
    size_t used = strlen(text);
    fuzz_key(number, id);
    for (size_t i = 0; i < sizeof id; i++) {
        const int length = snprintf(text + used, size - used, "%02x", (unsigned int)id[i]);
        fuzz_require(length == 2, "The list is too small.");
        used += 2;
    }
    fuzz_require(size - used > 1, "The list is too small.");
    text[used] = '\n';
    text[used + 1] = '\0';
}

static void make_files(const char *root)
{
    static const char lines[] = "alpha\nbeta gamma\r\nalpha\nno end";
    static const uint8_t wide[] = {0xFF, 0xFE, 'a', 0, '\n', 0, 'b', 0, 0x3D, 0xD8, 0x00, 0xDE};
    char path[PATH_BYTES];
    fuzz_remove(root, "w");
    fuzz_path(path, sizeof path, root, "w");
    fuzz_require(mkdir(path, S_IRWXU) == 0, "The folder w cannot be made.");
    fuzz_path(path, sizeof path, root, "w/d");
    fuzz_require(mkdir(path, S_IRWXU) == 0, "The folder d cannot be made.");
    fuzz_file(root, "w/a", lines, sizeof lines - 1);
    fuzz_file(root, "w/u", wide, sizeof wide);
    fuzz_file(root, "w/d/b.c", "int x;\n", 7);
    fuzz_path(path, sizeof path, root, "w/l");
    fuzz_require(symlink("a", path) == 0, "The link cannot be made.");
}

static void reset(const char *root)
{
    char keys[PATH_BYTES] = "";
    make_files(root);
    /* The holders here do not delete their folders. */
    fuzz_remove(root, "state/jobs");
    make_job(root);
    fuzz_remove(root, "state/login_delay");
    fuzz_remove(root, "state/no_compression");
    for (int i = 1; i <= KNOWN_KEYS; i++) {
        add_key(keys, sizeof keys, (uint8_t)i);
    }
    fuzz_file(root, "state/" ALR_TRUSTED_CONTROLLERS, keys, strlen(keys));
    fuzz_require(alr_password_write(state, &verifier), "The password cannot be saved.");
    for (size_t i = 0; i <= FUZZ_KEY_MASK; i++) {
        fuzz_key_has_access[i] = i >= 1 && i <= KNOWN_KEYS;
    }
    fuzz_reset_random();
}

static void check(const char *root)
{
    (void)root;
    for (int i = 0; i <= UNKNOWN_KEY; i++) {
        uint8_t id[ALR_TLS_KEY_ID_BYTES];
        fuzz_key((uint8_t)i, id);
        fuzz_require(fuzz_key_has_access[i] || !alr_trusted(state, ALR_TRUSTED_CONTROLLERS, id),
                     "A key got access without the password.");
    }
}

static void give_login(struct alr_io *io, uint8_t kind, const void *text, size_t size)
{
    uint8_t header[ALR_LOGIN_HEADER_BYTES] = {kind};
    alr_put_u16(header + 2, (uint16_t)size);
    fuzz_give(io, header, sizeof header);
    fuzz_give(io, text, size);
}

static void ask(struct alr_io *io)
{
    uint8_t binding[ALR_LOGIN_BINDING_BYTES];
    struct alr_login_text out;
    (void)memset(binding, 'b', sizeof binding); /* As in plain_tls.c. */
    fuzz_require(alr_login_ask(&login, binding, &out), "The login cannot start.");
    fuzz_forget_replies();
    give_login(io, ALR_LOGIN_TEXT, out.data, strlen(out.data));
}

static void answer(struct alr_io *io, const uint8_t *changes, size_t size)
{
    struct alr_login_text in;
    struct alr_login_text out;
    bool changed = false;
    if (io->reply_size <= ALR_LOGIN_HEADER_BYTES || io->reply[0] != ALR_LOGIN_TEXT ||
        io->reply_size - ALR_LOGIN_HEADER_BYTES >= sizeof in.data) {
        return;
    }
    const size_t length = io->reply_size - ALR_LOGIN_HEADER_BYTES;
    alr_copy(in.data, io->reply + ALR_LOGIN_HEADER_BYTES, length);
    in.data[length] = '\0';
    if (!alr_login_answer(&login, FUZZ_PASSWORD, &in, &out)) {
        return;
    }
    const size_t total = strlen(out.data);
    for (size_t i = 0; i + 1 < size; i += 2) {
        const char old = out.data[changes[i] % total];
        out.data[changes[i] % total] = (char)changes[i + 1];
        changed = changed || old != (char)changes[i + 1];
    }
    if (!changed) {
        /* This is a correct login, so its key gets access. The number of the key is in <stream>. */
        fuzz_key_has_access[io->stream & FUZZ_KEY_MASK] = true;
    }
    give_login(io, ALR_LOGIN_TEXT, out.data, total);
}

static void login_command(struct alr_io *io, const struct fuzz_command *command)
{
    if (command->kind == LOGIN_ASK) {
        ask(io);
    } else if (command->kind == LOGIN_ANSWER) {
        answer(io, command->data, command->size);
    } else if (command->size > 0) {
        give_login(io, command->data[0], command->data + 1, command->size - 1);
    }
}

static void connect_controller(const struct fuzz_command *command)
{
    struct alr_io *io = fuzz_connect(FUZZ_INCOMING);
    if (io == NULL) {
        return;
    }
    fuzz_start(io, command->data, command->size);
    if (command->size > 0 && (command->data[0] & FUZZ_LOGIN) != 0) {
        io->stream = command->data[0]; /* For a login: its key. */
    }
}

static void run_command(const struct fuzz_command *command)
{
    struct alr_io *io = fuzz_connection(FUZZ_INCOMING, command->number);
    const uint8_t kind = command->kind % KINDS;
    if (kind == CONNECT) {
        connect_controller(command);
    } else if (kind == TIME) {
        fuzz_time_passes((uint64_t)command->number * TIME_UNIT_MS);
    } else if (io == NULL) {
        return;
    } else if (kind == BYTES) {
        fuzz_give(io, command->data, command->size);
    } else if (kind == PACKET) {
        fuzz_packet(io, command->data, command->size);
    } else if (kind == REQUEST) {
        fuzz_request(io, command->data, command->size);
    } else if (kind == DATA) {
        fuzz_data(io, command->data, command->size);
    } else if (kind == END || kind == CANCEL) {
        fuzz_empty(io, kind == END ? ALR_PACKET_END : ALR_PACKET_CANCEL);
    } else if (kind == CLOSE) {
        io->ended = true;
    } else if (kind == STUCK) {
        io->stuck = !io->stuck;
    } else {
        login_command(io, &(struct fuzz_command){.kind = kind, .data = command->data, .size = command->size});
    }
}

static void run(const char *root)
{
    (void)root;
    const struct alr_server_options options = {.folder = state, .address = "127.0.0.1", .port = 1};
    (void)alr_server_run(&options); /* The Target Tool never ends here. */
    fuzz_require(false, "The Target Tool ended.");
}

int LLVMFuzzerInitialize(const int *argc, char ***argv)
{
    static const struct fuzz_program program = {
        .prepare = prepare, .reset = reset, .command = run_command, .check = check, .run = run};
    (void)argc;
    (void)argv;
    fuzz_open(&program);
    return 0;
}

int LLVMFuzzerTestOneInput(const uint8_t *data, size_t size)
{
    fuzz_run(data, size);
    return 0;
}
