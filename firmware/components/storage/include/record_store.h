#pragma once

#include <stddef.h>
#include <stdint.h>

#define STORE_ID_LENGTH 32
#define STORE_HASH_LENGTH 64
#define STORE_NOTE_LIMIT 8192
#define STORE_EXPORT_PAGE 8
#define STORE_PROVENANCE_LIMIT 1024
#define STORE_SEARCH_SCAN 32
#define STORE_ID_SCAN_LIMIT (4 * STORE_SEARCH_SCAN)
#define STORE_SEARCH_HITS 8
#define STORE_HEADROOM (256 * 1024)
#define STORE_SEARCH_INDEX_HITS 12
#define STORE_SEARCH_INDEX_HEADER_SIZE 8
#define STORE_SEARCH_INDEX_ENTRY_SIZE 467

typedef struct {
    char records[128];
    unsigned char scratch[STORE_NOTE_LIMIT];
    unsigned char provenance[STORE_PROVENANCE_LIMIT];
    int has_provenance;
    int search_needs_rebuild;
#ifdef ESP_PLATFORM
    int rename_noreplace; // VFS guarantees EEXIST without replacing the destination.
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

typedef struct {
    char id[STORE_ID_LENGTH + 1];
    unsigned score;
    char evidence_date[11];
} store_search_hit_t;

typedef struct {
    unsigned entries_read;
    unsigned scope_matches;
    unsigned hits;
    unsigned partial;
    unsigned file_opens;
    size_t bytes_read;
} store_search_stats_t;

typedef struct {
    unsigned file_opens;
    size_t bytes_read;
    uint64_t lookup_us, validation_us, space_us, write_us, sync_us;
    uint64_t index_us, index_sync_us, crypto_us, read_us, provenance_us;
    uint64_t create_us, promote_us, verify_us, index_flush_us, available_bytes;
    unsigned write_opens, sync_calls, index_sync_calls;
} store_io_stats_t;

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
// Requires a verified header from this store in the same single-owner operation.
int store_verify_inspected_body(record_store_t *store, const store_record_t *record);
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
int store_search_index_add(record_store_t *store, const char *id, const char *project,
                           const char *topic, const char *evidence_date,
                           const unsigned char *body, size_t size, int replayed);
int store_search_index_query(record_store_t *store, const char *project, const char *topic,
                             const char *from_date, const char *to_date,
                             const char *const *terms, unsigned term_count,
                             const uint8_t query_features[128], store_guard_t guard,
                             void *context, store_search_hit_t hits[STORE_SEARCH_INDEX_HITS],
                             unsigned *count, store_search_stats_t *stats);
void store_io_stats_reset(void);
void store_io_stats_read(store_io_stats_t *stats);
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

typedef struct {
    void *directory;
    uint32_t offset;
    uint32_t walked;
    uint32_t prefix;
    uint32_t walked_prefix;
    uint32_t indexed;
    uint32_t rejected;
    int complete;
} store_search_rebuild_t;

// Incremental crash recovery state (for .pending file promotion).
// Mirrors store_search_rebuild_t pattern for resumable operation.
#define RECOVERY_BATCH 16

typedef struct {
    void *directory;
    uint32_t offset;
    uint32_t scanned;
    uint32_t prefix;
    uint32_t walked_prefix;
    uint32_t recovered;
    uint32_t retained;
    int complete;
} store_recovery_t;

// Close before unmount. Durable progress is retained.
void store_search_rebuild_close(store_search_rebuild_t *job);
// Invalidate progress before changing the canonical directory.
int store_search_rebuild_restart(record_store_t *store, store_search_rebuild_t *job);
int store_search_rebuild_step(record_store_t *store, store_search_rebuild_t *job,
                              store_guard_t guard, void *context);
// Incremental recovery API (parallel to search rebuild).
void store_recovery_close(store_recovery_t *job);
int store_recovery_restart(record_store_t *store, store_recovery_t *job);
int store_recovery_step(record_store_t *store, store_recovery_t *job,
                        store_guard_t guard, void *context);
