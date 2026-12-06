#pragma once

#include <stddef.h>
#include <stdint.h>

#define STORE_ID_LENGTH 32
#define STORE_HASH_LENGTH 64
#define STORE_NOTE_LIMIT 8192
#define STORE_EXPORT_PAGE 8
#define STORE_HEADROOM (256 * 1024)

typedef struct {
    char records[96];
    unsigned char scratch[STORE_NOTE_LIMIT];
} record_store_t;

typedef struct {
    char id[STORE_ID_LENGTH + 1];
    char sha256[STORE_HASH_LENGTH + 1];
    size_t size;
} store_record_t;

typedef int (*store_sink_t)(const void *data, size_t size, void *context);
typedef int (*store_space_t)(uint64_t *available, void *context);
typedef int (*store_guard_t)(void *context);

// Single owner. Functions return 0 on success or an errno value.
int store_open(record_store_t *store, const char *trusted_mount);
int store_recover(record_store_t *store, store_guard_t guard, void *context,
                  unsigned *recovered, unsigned *retained);
int store_save(record_store_t *store, const char *id, const void *data, size_t size,
               store_space_t space, void *context, store_record_t *record, int *replayed);
int store_read(record_store_t *store, const char *id, store_record_t *record,
               store_sink_t sink, void *context);
int store_export(record_store_t *store, unsigned offset, store_sink_t sink, store_guard_t guard,
                 void *context, unsigned *next, int *more);
int store_valid_id(const char *id);
