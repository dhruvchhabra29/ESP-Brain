#include "brain_health.h"

#include <errno.h>
#include <string.h>

typedef struct {
    keeper_t *keeper;
    brain_health_t *report;
    int is_wiki;
    int as_of;
    unsigned stale_days;
} scan_t;

// Convert an already validated Gregorian date to an ordinal for day comparisons.
static int ordinal(const char *date)
{
    static const unsigned before_month[] = {0, 31, 59, 90, 120, 151, 181, 212, 243, 273, 304, 334};
    int year = (date[0] - '0') * 1000 + (date[1] - '0') * 100 + (date[2] - '0') * 10 + date[3] - '0';
    unsigned month = (date[5] - '0') * 10 + date[6] - '0';
    int day = (date[8] - '0') * 10 + date[9] - '0';
    int prior = year - 1;
    int leap = year % 4 == 0 && (year % 100 != 0 || year % 400 == 0);
    return 365 * prior + prior / 4 - prior / 100 + prior / 400 + (int)before_month[month - 1] +
           (month > 2 && leap) + day;
}

static int check_media(void *context)
{
    scan_t *scan = context;
    return scan->keeper->guard ? scan->keeper->guard(scan->keeper->context) : 0;
}

static int lint_record(const store_record_t *entry, void *context)
{
    scan_t *scan = context;
    brain_health_t *report = scan->report;
    keeper_t *keeper = scan->keeper;
    record_store_t *collection = scan->is_wiki ? keeper->wiki : keeper->inbox;
    store_record_t record;
    int error = store_inspect(collection, entry->id, &record);
    char project[CONTRIBUTION_ID_LIMIT + 1], topic[CONTRIBUTION_ID_LIMIT + 1], date[11];
    ++report->checked;
    if (!error) {
        error = vault_record_scope(collection->provenance, record.provenance_size, project, topic);
    }
    if (error == EILSEQ || error == ENOENT || error == EINVAL) {
        ++report->corrupt;
        return 0;
    }
    if (error) {
        return error;
    }
    if (scan->is_wiki) {
        char source[STORE_ID_LENGTH + 1], parent[STORE_ID_LENGTH + 1];
        error = vault_wiki_evidence(keeper->inbox, &record, collection->provenance, project, topic,
                                    source, parent, date);
        if (!error) {
            int current = vault_wiki_current(collection, project, topic, record.id,
                                            collection->provenance, record.provenance_size);
            if (current < 0) {
                return -current;
            }
            report->historical += !current;
            if (parent[0]) {
                error = store_inspect_header(collection, parent, &record);
                char parent_project[CONTRIBUTION_ID_LIMIT + 1], parent_topic[CONTRIBUTION_ID_LIMIT + 1];
                if (!error && (vault_record_scope(collection->provenance, record.provenance_size,
                                                 parent_project, parent_topic) ||
                               strcmp(project, parent_project) || strcmp(topic, parent_topic))) {
                    error = EILSEQ;
                }
            }
            if (!error && !current) {
                return 0;
            }
        }
        if (error == ENOENT || error == EILSEQ || error == EINVAL) {
            ++report->broken;
            return 0;
        }
        if (error) {
            return error;
        }
    } else {
        contribution_evidence_date(collection->provenance, record.provenance_size, date);
        if (keeper->jobs) {
            keeper_status_t status;
            error = keeper_status(keeper, record.id, &status);
            if (error == ENODEV || error == ETIMEDOUT) {
                return error;
            }
            if (error) {
                ++report->job_errors;
            } else {
                unsigned *counts[] = {&report->queued, &report->review, &report->approved,
                                      &report->archived, &report->duplicate};
                ++*counts[status.phase];
            }
        }
    }
    if (!scan->as_of || !date[0]) {
        ++report->unknown_time;
    } else {
        int days = scan->as_of - ordinal(date);
        report->unknown_time += days < 0;
        report->stale += days > (int)scan->stale_days;
    }
    return 0;
}

int brain_health_scan(keeper_t *keeper, int wiki, unsigned offset, const char *as_of,
                      unsigned stale_days, brain_health_t *health)
{
    if ((as_of && !contribution_valid_date(as_of)) || !stale_days || stale_days > 3650) {
        return EINVAL;
    }
    *health = (brain_health_t){0};
    scan_t scan = {keeper, health, wiki, as_of ? ordinal(as_of) : 0, stale_days};
    return store_list_ids(wiki ? keeper->wiki : keeper->inbox, offset, STORE_SEARCH_SCAN,
                          lint_record, check_media, &scan, &health->next, &health->more);
}
