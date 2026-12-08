#pragma once

#include "vault.h"

#define KEEPER_PAGE_PREFIX "keeper-"
#define KEEPER_DRAFT_LIMIT 2048

typedef enum {
    KEEPER_QUEUED,
    KEEPER_REVIEW,
    KEEPER_APPROVED,
    KEEPER_ARCHIVED,
    KEEPER_DUPLICATE,
} keeper_phase_t;

typedef struct {
    record_store_t *inbox;
    record_store_t *wiki;
    record_store_t *jobs;
    store_space_t space;
    store_guard_t guard;
    void *context;
} keeper_t;

typedef struct {
    keeper_phase_t phase;
    char revision[STORE_ID_LENGTH + 1];
    char draft_hash[STORE_HASH_LENGTH + 1];
} keeper_status_t;

// Call from the sole storage writer. The verified inbox is the durable queue.
int keeper_status(keeper_t *keeper, const char *source, keeper_status_t *status);
int keeper_prepare(keeper_t *keeper, const char *source, keeper_status_t *status);
int keeper_review(keeper_t *keeper, const char *source, store_sink_t sink, void *context);
int keeper_approve(keeper_t *keeper, const char *source, const char *draft_hash,
                   keeper_status_t *status);
int keeper_apply(keeper_t *keeper, const char *source, keeper_status_t *status);
const char *keeper_phase_name(keeper_phase_t phase);

// These entry points are for the physically authorized semantic worker.
// EALREADY means a verified semantic draft exists for the same provider binding.
int keeper_evidence(keeper_t *keeper, const char *source, const char *hash, const char *binding,
                    char *output, size_t capacity);
int keeper_stage_semantic(keeper_t *keeper, const char *source, const char *hash, const char *binding,
                          const char *draft, size_t size);
