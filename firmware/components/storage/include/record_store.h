#pragma once

#include <stddef.h>
#include <stdint.h>

#define STORE_ID_LENGTH 32
#define STORE_HASH_LENGTH 64
#define STORE_NOTE_LIMIT 8192
#define STORE_EXPORT_PAGE 8
#define STORE_PROVENANCE_LIMIT 1024
#define STORE_SEARCH_SCAN 32
#define STORE_SEARCH_HITS 8
#define STORE_HEADROOM (256 * 1024)

typedef struct {
    char records[128];
    unsigned char scratch[STORE_NOTE_LIMIT];
    unsigned char provenance[STORE_PROVENANCE_LIMIT];
    int has_provenance;
#ifdef ESP_PLATFORM
    const char *collection;
    const unsigned char *vault_key;
#endif
} record_store_t;

typedef struct {
    char id[STORE_ID_LENGTH + 1];
    char sha256[STORE_HASH_LENGTH + 1];
    size_t size;
    char provenance_sha256[STORE_HASH_LENGTH + 1];
    size_t provenance_size;
} store_record_t;

typedef struct {
    const void *note;
    size_t size;
    const void *provenance;
    size_t provenance_size;
} store_payload_t;

typedef int (*store_sink_t)(const void *data, size_t size, void *context);
typedef int (*store_space_t)(uint64_t *available, void *context);
typedef int (*store_guard_t)(void *context);
typedef int (*store_select_t)(const store_record_t *record, const unsigned char *metadata,
                              size_t size, void *context);
typedef int (*store_match_t)(const store_record_t *record, void *context);

// Single owner. Functions return 0 on success or an errno value.
// An optional guard returns an errno to cancel at the next checked I/O boundary.
int store_open(record_store_t *store, const char *trusted_mount);
int store_open_checkpoints(record_store_t *store, const char *trusted_mount);
int store_open_jobs(record_store_t *store, const char *trusted_mount);
int store_open_cache(record_store_t *store, const char *trusted_mount);
int store_open_wiki(record_store_t *store, const char *trusted_mount);
int store_open_inbox(record_store_t *store, const char *trusted_mount);
int store_recover(record_store_t *store, store_guard_t guard, void *context,
                  unsigned *recovered, unsigned *retained);
int store_save(record_store_t *store, const char *id, const void *data, size_t size,
               store_space_t space, store_guard_t guard, void *context,
               store_record_t *record, int *replayed);
int store_save_bundle(record_store_t *store, const char *id, const store_payload_t *payload,
                      store_space_t space, store_guard_t guard, void *context,
                      store_record_t *record, int *replayed);
int store_inspect_header(record_store_t *store, const char *id, store_record_t *record);
int store_inspect(record_store_t *store, const char *id, store_record_t *record);
int store_read_provenance(record_store_t *store, const char *id, store_record_t *record,
                          store_sink_t sink, void *context);
int store_read(record_store_t *store, const char *id, store_record_t *record,
               store_sink_t sink, void *context);
int store_read_visible(record_store_t *store, const char *id, int metadata_only,
                       store_select_t select, store_sink_t sink, void *context);
int store_find_visible(record_store_t *store, const char *keyword, store_select_t select,
                       store_match_t match, store_guard_t guard, void *context);
int store_find_visible_page(record_store_t *store, const char *keyword, unsigned offset,
                            store_select_t select, store_match_t match, store_guard_t guard,
                            void *context, unsigned *next, int *more);
int store_export(record_store_t *store, unsigned offset, store_sink_t sink, store_guard_t guard,
                 void *context, unsigned *next, int *more);
int store_sha256(const void *data, size_t size, char hash[STORE_HASH_LENGTH + 1]);
int store_find_keyword(record_store_t *store, const char *keyword, unsigned offset,
                       store_match_t match, store_guard_t guard, void *context,
                       unsigned *next, int *more);
// NULL keyword visits all selected records. Selector returns 1, 0, or -errno.
int store_find_filtered(record_store_t *store, const char *keyword, unsigned offset,
                        store_select_t select, store_match_t match, store_guard_t guard,
                        void *context, unsigned *next, int *more);
int store_valid_keyword(const char *word);
int store_valid_id(const char *id);
// Enumerate committed IDs without opening bodies. Offset is in directory entries.
int store_list_ids(record_store_t *store, unsigned offset, unsigned limit,
                   store_match_t match, store_guard_t guard, void *context,
                   unsigned *next, int *more);
