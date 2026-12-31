#include "platform/disk.h"
#include "platform/memory.h"
#include "platform/platform.h"
#include "target/operations_list.h"
#include "target/version.h"

/* Writes a full file. The old file stays until all data is here.
 * Arguments: path. Data: the content of the file, then END.
 * Result: the text is the version of the new file. */

struct writing {
    struct alr_disk_replace replace;
    struct alr_version version;
    uint64_t commit_end; /* 0: the commit did not start. */
};

static struct writing *writings; /* ALR_MAX_REQUESTS entries. */

bool alr_write_open(void)
{
    writings = alr_start_memory(ALR_MAX_REQUESTS, sizeof *writings);
    return writings != NULL;
}

static void fail(struct alr_request *request, enum alr_disk_status status)
{
    alr_request_finish(request, ALR_STATUS_FAILED, 0, alr_disk_text(status));
}

bool alr_write_start(struct alr_request *request, const uint8_t *arguments, size_t size)
{
    char path[ALR_MAX_FILE_PATH_BYTES];
    struct writing *writing = &writings[request->slot];
    if (!alr_request_path(request, arguments, size, path)) {
        return false;
    }
    writing->commit_end = 0;
    writing->version.hash = NULL;
    const enum alr_disk_status status = alr_disk_replace_start(path, &writing->replace);
    if (status != ALR_DISK_OK || !alr_version_start(&writing->version)) {
        alr_write_stop(request);
        fail(request, status == ALR_DISK_OK ? ALR_DISK_FAILED : status);
        return false;
    }
    return true;
}

bool alr_replace_finish(struct alr_request *request, struct alr_disk_replace *replace, struct alr_version *version,
                        uint32_t code, uint64_t *end)
{
    const uint64_t now = alr_platform_now_ms();
    char text[ALR_FILE_VERSION_CHARS + 1];
    if (*end == 0) {
        *end = now + ALR_REPLACE_MS;
    }
    const enum alr_disk_status status = alr_disk_replace_commit(replace);
    if (status == ALR_DISK_BUSY && now < *end) {
        return false;
    }
    if (status != ALR_DISK_OK) {
        fail(request, status);
    } else if (!alr_version_text(version, text)) {
        alr_request_finish(request, ALR_STATUS_FAILED, 0, "The file was written, but its version is not known.");
    } else {
        alr_request_finish(request, ALR_STATUS_OK, code, text);
    }
    return true;
}

bool alr_write_step(struct alr_request *request)
{
    struct writing *writing = &writings[request->slot];
    struct alr_chunk chunk;
    if (alr_stream_peek(request->stream, &chunk)) {
        const enum alr_disk_status status = alr_disk_replace_write(&writing->replace, chunk.data, chunk.size);
        if (status != ALR_DISK_OK || !alr_version_add(&writing->version, chunk.data, chunk.size)) {
            fail(request, status == ALR_DISK_OK ? ALR_DISK_FAILED : status);
        }
        alr_stream_consume(request->stream, chunk.size);
        return true;
    }
    if (alr_stream_ended(request->stream)) {
        return alr_replace_finish(request, &writing->replace, &writing->version, 0, &writing->commit_end);
    }
    return false;
}

void alr_write_stop(struct alr_request *request)
{
    struct writing *writing = &writings[request->slot];
    alr_disk_replace_stop(&writing->replace);
    alr_version_stop(&writing->version);
}
