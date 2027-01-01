#include "cli/job_record.h"

#include <inttypes.h>
#include <stdio.h>

#include "cli/output.h"
#include "common/bytes.h"
#include "common/fields.h"
#include "common/job.h"
#include "common/safe_text.h"

static void read_field(struct alr_job_record *record, const struct alr_field *field)
{
    const uint64_t number = alr_field_number(field);
    switch (field->tag) {
    case ALR_JOB_NUMBER:
        record->number = number;
        break;
    case ALR_JOB_STATE:
        record->state = number;
        break;
    case ALR_JOB_CODE:
        record->code = (uint32_t)number;
        break;
    case ALR_JOB_SECONDS:
        record->seconds = number;
        break;
    case ALR_JOB_POSITION:
        record->position = number;
        break;
    case ALR_JOB_OWN:
        record->own = number != 0;
        break;
    case ALR_JOB_OUTPUT_FAILED:
        record->output_failed = number != 0;
        break;
    case ALR_JOB_COMMAND:
        alr_field_text(field, record->command, sizeof record->command);
        break;
    case ALR_JOB_CONTROLLER_NAME:
        alr_field_text(field, record->controller, sizeof record->controller);
        break;
    case ALR_JOB_CONTROLLER_ID:
        if (field->size >= sizeof record->controller_id) {
            alr_copy(record->controller_id, field->value, sizeof record->controller_id);
            record->controller_known = true;
        }
        break;
    default:
        break; /* A newer Target Tool can send more. */
    }
}

void alr_job_record_read(struct alr_job_record *record, const struct alr_chunk *chunk)
{
    struct alr_field field;
    size_t at = 0;
    *record = (struct alr_job_record){.number = 0};
    while (alr_fields_next(chunk->data, chunk->size, &at, &field)) {
        read_field(record, &field);
    }
    alr_safe_text(record->command, ALR_SAFE_SENTENCE);
    alr_safe_text(record->controller, ALR_SAFE_SENTENCE);
}

const char *alr_job_state_name(uint64_t state)
{
    switch (state) {
    case ALR_JOB_RUNS:
        return "runs";
    case ALR_JOB_ENDED:
        return "ended";
    case ALR_JOB_STOPPED:
        return "stopped";
    default:
        return "lost";
    }
}

void alr_job_describe(const struct alr_job_record *record, char *text, size_t size)
{
    /* The caller gives a buffer with sufficient space. */
    if (record->state == ALR_JOB_ENDED) {
        /* A text that is too long is cut. */
        (void)snprintf(text, size, "ended with exit code %" PRIu32, record->code);
    } else {
        /* A text that is too long is cut. */
        (void)snprintf(text, size, "%s%s",
                       record->state == ALR_JOB_STOPPED ? "was "
                       : record->state == ALR_JOB_LOST  ? "is "
                                                        : "",
                       alr_job_state_name(record->state));
    }
}

void alr_job_record_line(const struct alr_job_record *record, char line[ALR_JOB_LINE_BYTES])
{
    char state[ALR_MAX_ADDRESS_BYTES];
    char time[sizeof "18446744073709551615 s"] = "-";
    char controller[ALR_MAX_ADDRESS_BYTES + sizeof " (01234567)"] = "this Controller";
    alr_job_describe(record, state, sizeof state);
    /* Each text fits. */
    if (record->state != ALR_JOB_LOST) {
        (void)snprintf(time, sizeof time, "%" PRIu64 " s", record->seconds);
    }
    if (!record->own && !record->controller_known) {
        (void)snprintf(controller, sizeof controller, "unknown Controller");
    } else if (!record->own) {
        (void)snprintf(controller, sizeof controller, "%s (%08" PRIx32 ")", record->controller,
                       alr_get_u32(record->controller_id));
    }
    (void)snprintf(line, ALR_JOB_LINE_BYTES, "%" PRIu64 "  %s  %s  %s  %s\n", record->number, state, time, controller,
                   record->command);
}

void alr_job_record_row(const struct alr_job_record *record)
{
    char id[sizeof "01234567"] = "";
    if (record->controller_known) {
        (void)snprintf(id, sizeof id, "%08" PRIx32, alr_get_u32(record->controller_id)); /* It always fits. */
    }
    alr_output_list("jobs");
    alr_output_row();
    alr_output_row_number("job", record->number);
    alr_output_row_known("state", alr_job_state_name(record->state));
    if (record->state == ALR_JOB_ENDED || record->state == ALR_JOB_STOPPED) {
        alr_output_row_number("jobExitCode", record->code);
    } else {
        alr_output_row_null("jobExitCode");
    }
    if (record->state == ALR_JOB_LOST) {
        alr_output_row_null("seconds");
    } else {
        alr_output_row_number("seconds", record->seconds);
    }
    alr_output_row_known("command", record->command);
    alr_output_row_known("controller", record->controller_known ? record->controller : "");
    alr_output_row_known("controllerId", id);
    alr_output_row_bool("own", record->own);
}
