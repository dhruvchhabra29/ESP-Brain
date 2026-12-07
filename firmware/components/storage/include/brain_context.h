#pragma once

#include "record_store.h"

#define CONTEXT_MIN_BUDGET 256
#define CONTEXT_MAX_BUDGET 4096
#define CONTEXT_CHECKPOINT_LIMIT 64

typedef struct {
    const char *project;
    const char *topic;
    const char *keyword;
    const char *source_id; // Optional exact inbox source, mutually exclusive with keyword ranking.
    const char *from_date;
    const char *to_date;
    size_t budget; // ASCII output: byte and character counts are equal.
    int json;
    int history;
    int hybrid;
} context_query_t;

#define CONTEXT_HYBRID_QUERY_LIMIT 32
int context_valid_hybrid_query(const char *query);

int context_compile(record_store_t *inbox, record_store_t *wiki, const context_query_t *query,
                    store_guard_t guard, void *context, char *output, size_t capacity,
                    size_t *size);
int context_checkpoint_latest(record_store_t *checkpoints, const char *project, const char *topic,
                              store_guard_t guard, void *context, store_record_t *head);
int context_checkpoint_save(record_store_t *checkpoints, const context_query_t *query,
                            const char *data, size_t size, store_space_t space,
                            store_guard_t guard, void *context, store_record_t *record,
                            int *replayed);
