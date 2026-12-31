#include <string.h>

#include "common/bytes.h"
#include "platform/memory.h"
#include "target/operations_list.h"
#include "target/pattern.h"
#include "target/visit.h"

/* LIST and FIND. See common/found.h. */

/* Entries in one turn, so that the other requests also get turns. */
enum { ENTRIES = 64, NUMBER_BYTES = 8 };

struct finding {
    struct alr_visit *visit; /* NULL: the request waits for one. */
    bool lists;              /* LIST: only the entries of the folder, with size and time. */
    struct alr_pattern pattern;
    char path[ALR_MAX_FILE_PATH_BYTES];
};

static struct finding *findings; /* ALR_MAX_REQUESTS entries. */

bool alr_find_open(void)
{
    findings = alr_start_memory(ALR_MAX_REQUESTS, sizeof *findings);
    return findings != NULL;
}

bool alr_list_start(struct alr_request *request, const uint8_t *arguments, size_t size)
{
    struct finding *finding = &findings[request->slot];
    finding->visit = NULL;
    finding->lists = true;
    return alr_request_path(request, arguments, size, finding->path);
}

bool alr_request_pattern(struct alr_request *request, const uint8_t **data, size_t *size, struct alr_pattern *pattern)
{
    if (*size < sizeof(uint16_t)) {
        return false;
    }
    const size_t length = alr_get_u16(*data);
    if (length > *size - sizeof(uint16_t)) {
        return false;
    }
    const char *error = alr_pattern_parse(pattern, *data + sizeof(uint16_t), length);
    if (error != NULL) {
        alr_request_finish(request, ALR_STATUS_BAD_REQUEST, 0, error);
        return false;
    }
    *data += sizeof(uint16_t) + length;
    *size -= sizeof(uint16_t) + length;
    return true;
}

bool alr_find_start(struct alr_request *request, const uint8_t *arguments, size_t size)
{
    struct finding *finding = &findings[request->slot];
    finding->visit = NULL;
    finding->lists = false;
    return alr_request_pattern(request, &arguments, &size, &finding->pattern) &&
           alr_request_path(request, arguments, size, finding->path);
}

static void put_u64(uint8_t *bytes, uint64_t value)
{
    alr_put_u32(bytes, (uint32_t)(value >> 32U));
    alr_put_u32(bytes + 4, (uint32_t)(value & UINT32_MAX));
}

static void list_entry(struct alr_visit *visit)
{
    struct alr_walk *walk = &visit->walk;
    const enum alr_disk_status status = alr_folder_details(alr_walk_folder(walk), &walk->entry);
    if (status != ALR_DISK_OK) {
        alr_visit_failed(visit, walk->path, status);
        return;
    }
    const size_t length = strlen(walk->path);
    uint8_t *record = alr_visit_record(visit, ALR_LIST_HEADER_BYTES + length);
    record[0] = (uint8_t)walk->entry.kind;
    put_u64(record + 1, walk->entry.size);
    put_u64(record + 1 + NUMBER_BYTES, (uint64_t)walk->entry.modified);
    alr_copy(record + ALR_LIST_HEADER_BYTES, walk->path, length);
}

static void find_entry(const struct finding *finding, struct alr_visit *visit)
{
    struct alr_walk *walk = &visit->walk;
    if (alr_pattern_matches(&finding->pattern, walk->path)) {
        const size_t length = strlen(walk->path);
        uint8_t *record = alr_visit_record(visit, ALR_FIND_HEADER_BYTES + length);
        record[0] = (uint8_t)walk->entry.kind;
        alr_copy(record + ALR_FIND_HEADER_BYTES, walk->path, length);
    }
    if (walk->entry.kind == ALR_ENTRY_FOLDER) {
        const enum alr_disk_status status = alr_walk_enter(walk);
        if (status != ALR_DISK_OK) {
            alr_visit_failed(visit, walk->path, status);
        }
    }
}

bool alr_find_step(struct alr_request *request)
{
    struct finding *finding = &findings[request->slot];
    if (finding->visit == NULL) {
        finding->visit = alr_visit_get(request);
        if (finding->visit == NULL) {
            return false;
        }
        const enum alr_disk_status status = alr_walk_start(&finding->visit->walk, finding->path);
        if (status != ALR_DISK_OK) {
            alr_request_finish(request, ALR_STATUS_FAILED, 0, alr_disk_text(status));
            return true;
        }
    }
    struct alr_visit *visit = finding->visit;
    for (int i = 0; i < ENTRIES && !visit->ended; i++) {
        if (!alr_visit_ready(request, visit)) {
            return i > 0;
        }
        const enum alr_walk_event event = alr_walk_next(&visit->walk);
        if (event == ALR_WALK_END) {
            visit->ended = true;
        } else if (event == ALR_WALK_ERROR) {
            alr_visit_failed(visit, visit->walk.path, visit->walk.status);
        } else if (event == ALR_WALK_ENTRY && finding->lists) {
            list_entry(visit);
        } else if (event == ALR_WALK_ENTRY) {
            find_entry(finding, visit);
        }
    }
    return visit->ended ? alr_visit_finish(request, visit) : true;
}

void alr_find_stop(struct alr_request *request)
{
    struct finding *finding = &findings[request->slot];
    alr_visit_free(finding->visit);
    finding->visit = NULL;
}
