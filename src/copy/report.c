#include <stdio.h>
#include <string.h>

#include "common/safe_text.h"
#include "copy/copy.h"

enum alr_copy_state alr_copy_fail(struct alr_copy_report *report, enum alr_disk_status status, const char *path,
                                  const char *relative)
{
    /* A text that is too long is cut. */
    (void)snprintf(report->error, sizeof report->error, "%s Path: %s%s%s", alr_disk_text(status), path,
                   relative[0] == '\0' ? "" : "/", relative);
    alr_safe_text(report->error, ALR_SAFE_NAME);
    return ALR_COPY_FAILED;
}

enum alr_copy_state alr_copy_fail_text(struct alr_copy_report *report, const char *text)
{
    (void)snprintf(report->error, sizeof report->error, "%s", text); /* A text that is too long is cut. */
    return ALR_COPY_FAILED;
}

void alr_copy_skip(struct alr_copy_report *report, enum alr_copy_kind kind, const char *path)
{
    report->skipped++;
    report->has_note = true;
    /* A text that is too long is cut. */
    (void)snprintf(report->note, sizeof report->note, "not copied, because it is %s: %s",
                   kind == ALR_COPY_LINK ? "a link" : "not a normal file", path);
    alr_safe_text(report->note, ALR_SAFE_NAME);
}
