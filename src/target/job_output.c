#include "target/job_output.h"

#include <assert.h>
#include <stdio.h>

#include "common/bytes.h"
#include "common/limits.h"

enum { HEADER_BYTES = 4, FIRST_CHANNEL = 1, LAST_CHANNEL = 2, KEPT_PARTS = ALR_JOB_START_PARTS + ALR_JOB_END_PARTS };
enum { FOUND_PARTS = 2 * KEPT_PARTS };

_Static_assert((uint64_t)KEPT_PARTS * ALR_JOB_PART_BYTES == ALR_MAX_JOB_OUTPUT_BYTES,
               "The parts must give the limit of the spec.");

static bool part_path(const char *folder, uint32_t part, char *path, size_t size)
{
    char name[sizeof "4294967295"];
    const int length = snprintf(name, sizeof name, "%lu", (unsigned long)part);
    return length > 0 && (size_t)length < sizeof name && alr_path_join(folder, name, path, size);
}

/* Starts a new part, and deletes an old one if there are too many. */
static bool open_part(struct alr_saved_writer *writer, uint32_t part)
{
    char path[ALR_MAX_PATH_BYTES];
    alr_saved_close(writer);
    if (part >= KEPT_PARTS && part_path(writer->folder, part - ALR_JOB_END_PARTS, path, sizeof path)) {
        (void)alr_file_remove(path); /* If it fails, the output needs more space, but it is complete. */
    }
    writer->part = part;
    writer->open = part_path(writer->folder, part, path, sizeof path) && alr_store_create(path, &writer->file);
    return writer->open;
}

void alr_saved_add(struct alr_saved_writer *writer, uint8_t channel, const uint8_t *data, size_t size)
{
    static uint8_t record[HEADER_BYTES + ALR_BLOCK_BYTES];
    assert(size > 0 && size <= ALR_BLOCK_BYTES && channel >= FIRST_CHANNEL && channel <= LAST_CHANNEL);
    if (writer->failed) {
        return;
    }
    uint64_t part = writer->position / ALR_JOB_PART_BYTES;
    if ((writer->position % ALR_JOB_PART_BYTES) + HEADER_BYTES + size > ALR_JOB_PART_BYTES) {
        part++;
        writer->position = part * ALR_JOB_PART_BYTES;
    }
    record[0] = channel;
    record[1] = 0;
    alr_put_u16(record + 2, (uint16_t)size);
    alr_copy(record + HEADER_BYTES, data, size);
    if (part > UINT32_MAX || ((!writer->open || writer->part != part) && !open_part(writer, (uint32_t)part)) ||
        !alr_store_add(&writer->file, record, HEADER_BYTES + size)) {
        writer->failed = true;
        return;
    }
    writer->position += HEADER_BYTES + size;
}

void alr_saved_close(struct alr_saved_writer *writer)
{
    if (writer->open) {
        alr_store_close(&writer->file);
        writer->open = false;
    }
}

/* The part does not exist. The writer deletes only parts between the start and the end. */
static enum alr_saved_status read_gap(uint64_t position, uint64_t newest, struct alr_saved_part *output)
{
    const uint64_t part = position / ALR_JOB_PART_BYTES;
    if (part < ALR_JOB_START_PARTS || newest < KEPT_PARTS || part + ALR_JOB_END_PARTS > newest) {
        return ALR_SAVED_END; /* It was deleted a moment ago. Then <end> soon has a new value. */
    }
    output->next = (newest + 1 - ALR_JOB_END_PARTS) * ALR_JOB_PART_BYTES;
    output->missing = output->next - position;
    output->size = 0;
    return ALR_SAVED_GAP;
}

enum alr_saved_status alr_saved_read(const char *folder, uint64_t position, uint64_t end,
                                       struct alr_saved_part *output)
{
    static uint8_t record[HEADER_BYTES + ALR_BLOCK_BYTES];
    char path[ALR_MAX_PATH_BYTES];
    size_t done = 0;
    if (position >= end) {
        return ALR_SAVED_END;
    }
    const uint64_t newest = (end - 1) / ALR_JOB_PART_BYTES;
    /* The last bytes of a part can be free. Then the next record is at the start of the next part. */
    for (int i = 0; i < 2 && done == 0 && position < end; i++) {
        const uint64_t part = position / ALR_JOB_PART_BYTES;
        if (part > UINT32_MAX || !part_path(folder, (uint32_t)part, path, sizeof path)) {
            return ALR_SAVED_WRONG;
        }
        const enum alr_file_status status =
            alr_store_read(path, (uint32_t)(position % ALR_JOB_PART_BYTES), record, sizeof record, &done);
        if (status == ALR_FILE_MISSING) {
            return read_gap(position, newest, output);
        }
        if (status != ALR_FILE_OK) {
            return ALR_SAVED_WRONG;
        }
        position = done == 0 ? (part + 1) * ALR_JOB_PART_BYTES : position;
    }
    if (done == 0) {
        return ALR_SAVED_END;
    }
    const size_t size = done < HEADER_BYTES ? 0 : alr_get_u16(record + 2);
    if (size == 0 || size > ALR_BLOCK_BYTES || record[0] < FIRST_CHANNEL || record[0] > LAST_CHANNEL ||
        record[1] != 0 || HEADER_BYTES + size > done || position + HEADER_BYTES + size > end) {
        return ALR_SAVED_WRONG;
    }
    *output = (struct alr_saved_part){.channel = record[0],
                                  .data = record + HEADER_BYTES,
                                  .size = size,
                                  .next = position + HEADER_BYTES + size};
    return ALR_SAVED_DATA;
}

uint64_t alr_saved_find_end(const char *folder)
{
    uint32_t parts[FOUND_PARTS];
    uint64_t end = 0;
    const size_t count = alr_folder_numbers(folder, parts, FOUND_PARTS);
    for (size_t i = 0; i < count; i++) {
        const uint64_t after = ((uint64_t)parts[i] + 1) * ALR_JOB_PART_BYTES;
        end = after > end ? after : end;
    }
    return end;
}
