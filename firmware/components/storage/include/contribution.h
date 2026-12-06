#pragma once

#include "record_store.h"

#define CONTRIBUTION_ID_LIMIT 48
#define CONTRIBUTION_TITLE_LIMIT 120

typedef struct {
    const char *project_id;
    const char *contributor;
    const char *source_id;
    const char *title;
    const char *created_at;   // YYYY-MM-DDTHH:MM:SSZ, or NULL when unknown
    const char *evidence_date; // YYYY-MM-DD, or NULL when unknown
    const void *source;
    size_t source_size;
} contribution_t;

int contribution_save(record_store_t *inbox, const contribution_t *report,
                      store_space_t space, store_guard_t guard, void *context,
                      store_record_t *record, int *replayed);
