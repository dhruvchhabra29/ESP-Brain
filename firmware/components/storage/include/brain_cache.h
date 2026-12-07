#pragma once

#include "vault.h"

#define CACHE_ANSWER_LIMIT 4096

typedef struct {
    const char *project;
    const char *revision;
    const char *provider;
    const char *model;
    const char *generated; // YYYY-MM-DD or NULL when unknown
    const void *body;      // Portable Markdown with original query and answer.
    size_t size;
} cache_answer_t;

int brain_cache_save(record_store_t *cache, record_store_t *wiki, record_store_t *inbox,
                     const cache_answer_t *answer, store_space_t space, store_guard_t guard,
                     void *context, store_record_t *record, int *replayed);
int brain_cache_read(record_store_t *cache, record_store_t *wiki, record_store_t *inbox,
                     const char *id, const char *project, store_sink_t sink, void *context);
