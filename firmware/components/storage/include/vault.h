#pragma once

#include "contribution.h"
#include "brain_vector.h"

#define VAULT_INDEX_LIMIT 128
#define VAULT_INDEX_SCAN_LIMIT 512
#define VAULT_WIKI_HOPS 32

typedef struct {
    char id[STORE_ID_LENGTH + 1];
    char hash[STORE_HASH_LENGTH + 1];
    char project[CONTRIBUTION_ID_LIMIT + 1];
} vault_index_entry_t;

typedef struct {
    vault_index_entry_t entries[VAULT_INDEX_LIMIT];
    unsigned count;
    int partial;
    int valid;
} vault_index_t;

typedef struct {
    const char *project;
    const char *topic;
    const char *page;
} vault_page_t;

typedef struct {
    vault_page_t page;
    const char *parent;
    const char *source_id;
    const void *body;
    size_t size;
} vault_revision_t;

int vault_index_rebuild(vault_index_t *index, record_store_t *inbox,
                        store_guard_t guard, void *context);
int vault_index_duplicate(const vault_index_t *index, const char *id,
                          char duplicate[STORE_ID_LENGTH + 1]);
int vault_index_duplicate_lookup(const vault_index_t *index, record_store_t *inbox, const char *id,
                                store_guard_t guard, void *context,
                                char duplicate[STORE_ID_LENGTH + 1]);
int vault_wiki_save(record_store_t *wiki, record_store_t *inbox, const vault_revision_t *revision,
                    store_space_t space, store_guard_t guard, void *context,
                    store_record_t *record, int *replayed);
int vault_wiki_head(record_store_t *wiki, const vault_page_t *page, const char *after,
                    store_guard_t guard, void *context,
                    char head[STORE_ID_LENGTH + 1], int *more);

int vault_wiki_current(record_store_t *wiki, const char *project, const char *topic,
                       const char *revision, const unsigned char *metadata, size_t size);

int vault_wiki_evidence(record_store_t *inbox, const store_record_t *revision,
                        const unsigned char *metadata, const char *project, const char *topic,
                        char source[STORE_ID_LENGTH + 1], char parent[STORE_ID_LENGTH + 1],
                        char date[11]);

int vault_wiki_evidence_for(record_store_t *inbox, const store_record_t *revision,
                            const unsigned char *metadata, const char *project, const char *topic,
                            const char *expected_source, char source[STORE_ID_LENGTH + 1],
                            char parent[STORE_ID_LENGTH + 1], char date[11]);

int vault_vector_index_rebuild(vector_index_t *index, record_store_t *inbox,
                               store_guard_t guard, void *context);
int vault_vector_index_duplicate(const vector_index_t *index, const char *id,
                                 char duplicate[STORE_ID_LENGTH + 1]);
int vault_vector_index_add(vector_index_t *index, record_store_t *inbox,
                           const char *id, store_guard_t guard, void *context);
