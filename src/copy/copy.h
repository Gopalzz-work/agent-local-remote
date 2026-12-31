#ifndef ALR_COPY_COPY_H
#define ALR_COPY_COPY_H

/* The two sides of a copy. The CLI and the Target Tool both use them. See common/copy.h for the format. */

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#include "common/copy.h"
#include "link/link.h"
#include "platform/disk.h"
#include "platform/tree.h"

enum alr_copy_state { ALR_COPY_MORE, ALR_COPY_DONE, ALR_COPY_FAILED };

struct alr_copy_report {
    uint64_t files;
    uint64_t folders;
    uint64_t bytes;
    uint64_t skipped;
    bool has_note; /* <note> is about a skipped entry. The user of the report sets it to false. */
    char note[ALR_MAX_RESULT_TEXT_BYTES + 1];
    char error[ALR_MAX_RESULT_TEXT_BYTES + 1]; /* After FAILED. */
};

/* File names that get the execute permission. "*" is each text, and "?" is one byte. */
struct alr_copy_patterns {
    size_t count;
    const char *values[ALR_MAX_EXECUTABLE_PATTERNS];
};

struct alr_sender {
    struct alr_copy_report report;
    const struct alr_copy_patterns *executable;
    struct alr_tree tree;
    struct alr_disk_file file;
    uint64_t file_bytes;
    size_t waiting; /* The part of <block> that did not go out. */
    uint8_t channel;
    uint8_t block[ALR_BLOCK_BYTES];
};

/* <executable> can be NULL. After false, <report.error> has the reason. Call alr_sender_stop in each case. */
bool alr_sender_start(struct alr_sender *sender, const char *path, const struct alr_copy_patterns *executable);
/* Moves one block at most. After DONE, all entries are in the stream, but not the end of the stream. */
enum alr_copy_state alr_sender_step(struct alr_sender *sender, struct alr_stream *stream, bool *moved);
void alr_sender_stop(struct alr_sender *sender);

struct alr_receiver_level {
    size_t length; /* The part of <path> that is this folder. */
    uint32_t mode;
    bool made;
};

struct alr_receiver {
    struct alr_copy_report report;
    struct alr_disk_replace replace;
    uint64_t file_bytes;
    uint64_t commit_end; /* 0: the file is not complete. */
    size_t unsaved;
    size_t depth;
    size_t used; /* The part of <record> that is here. */
    bool started;
    bool file_open;
    bool done; /* The source is complete. */
    struct alr_receiver_level levels[ALR_MAX_TREE_DEPTH];
    char path[ALR_MAX_FILE_PATH_BYTES]; /* The open folder or file. */
    uint8_t record[ALR_COPY_RECORD_BYTES + 1];
};

/* <path> gets the source. A folder that exists there gets the new entries, and its other entries stay. */
void alr_receiver_start(struct alr_receiver *receiver, const char *path);
/* Takes one block at most. The data is from another PC, and each part of it is checked. DONE means that the
 * source is complete. More data after it is an error. */
enum alr_copy_state alr_receiver_step(struct alr_receiver *receiver, struct alr_stream *stream, bool *moved);
/* Deletes the file that is not complete, if there is one. */
void alr_receiver_stop(struct alr_receiver *receiver);

/* report.c */
/* Both return FAILED. <path> comes from another PC, so control characters are replaced. */
enum alr_copy_state alr_copy_fail(struct alr_copy_report *report, enum alr_disk_status status, const char *path);
enum alr_copy_state alr_copy_fail_text(struct alr_copy_report *report, const char *text);
void alr_copy_skip(struct alr_copy_report *report, enum alr_copy_kind kind, const char *path);

#endif
