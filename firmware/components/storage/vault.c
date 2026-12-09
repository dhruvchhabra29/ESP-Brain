#include "vault.h"

#include <errno.h>
#include <stdio.h>
#include <string.h>

#include "brain_context.h"
#include "brain_embedding.h"

static int copy_sink(const void *data, size_t size, void *context)
{
    unsigned char *dest = context;
    memcpy(dest, data, size);
    return 0;
}

typedef struct {
    vault_index_t *index;
    const record_store_t *store;
    store_guard_t guard;
    void *context;
} index_build_t;

static int index_guard(void *context)
{
    index_build_t *build = context;
    return build->guard ? build->guard(build->context) : 0;
}

static int add_index_entry(const store_record_t *record, void *context)
{
    index_build_t *build = context;
    vault_index_t *index = build->index;
    if (index->count == VAULT_INDEX_LIMIT) {
        return ENOBUFS;
    }
    vault_index_entry_t *entry = &index->entries[index->count];
    char topic[CONTRIBUTION_ID_LIMIT + 1];
    int error = vault_record_scope(build->store->provenance, record->provenance_size,
                                   entry->project, topic);
    if (error) {
        return error;
    }
    strcpy(entry->id, record->id);
    strcpy(entry->hash, record->sha256);
    ++index->count;
    return 0;
}

int vault_index_rebuild(vault_index_t *index, record_store_t *inbox,
                        store_guard_t guard, void *context)
{
    index->count = 0;
    index->partial = 0;
    index->valid = 0;
    index_build_t build = {index, inbox, guard, context};
    unsigned next = 0;
    int error, more;
    do {
        error = store_find_filtered(inbox, NULL, next, NULL, add_index_entry,
                                    index_guard, &build, &next, &more);
        if (error == ENOBUFS) {
            index->partial = 1;
            error = 0;
            break;
        }
    } while (!error && more && next < VAULT_INDEX_SCAN_LIMIT);
    if (more) {
        index->partial = 1;
    }
    index->valid = !error;
    return error;
}

int vault_index_duplicate(const vault_index_t *index, const char *id,
                          char duplicate[STORE_ID_LENGTH + 1])
{
    duplicate[0] = 0;
    if (!index->valid || !store_valid_id(id)) {
        return EINVAL;
    }
    const vault_index_entry_t *source = NULL;
    for (unsigned i = 0; i < index->count; ++i) {
        if (strcmp(index->entries[i].id, id) == 0) {
            source = &index->entries[i];
            break;
        }
    }
    if (!source) {
        return index->partial ? EAGAIN : ENOENT;
    }
    for (unsigned i = 0; i < index->count; ++i) {
        const vault_index_entry_t *entry = &index->entries[i];
        if (entry != source && strcmp(entry->hash, source->hash) == 0 &&
            strcmp(entry->project, source->project) == 0 &&
            (!duplicate[0] || strcmp(entry->id, duplicate) < 0)) {
            strcpy(duplicate, entry->id);
        }
    }
    return !duplicate[0] && index->partial ? EAGAIN : 0;
}

typedef struct {
    record_store_t *store;
    const store_record_t *source;
    const char *project;
    char *duplicate;
    store_guard_t guard;
    void *guard_context;
} duplicate_scan_t;

static int duplicate_scan_guard(void *context)
{
    duplicate_scan_t *scan = context;
    return scan->guard ? scan->guard(scan->guard_context) : 0;
}

static int find_duplicate_record(const store_record_t *record, void *context)
{
    duplicate_scan_t *scan = context;
    store_record_t verified;
    int error = store_inspect_header(scan->store, record->id, &verified);
    if (error) {
        return error;
    }
    if (strcmp(verified.id, scan->source->id) == 0 ||
        strcmp(verified.sha256, scan->source->sha256) != 0) {
        return 0;
    }
    char project[CONTRIBUTION_ID_LIMIT + 1], topic[CONTRIBUTION_ID_LIMIT + 1];
    error = vault_record_scope(scan->store->provenance, verified.provenance_size, project, topic);
    if (error) {
        return error;
    }
    if (strcmp(project, scan->project) == 0 &&
        (!scan->duplicate[0] || strcmp(verified.id, scan->duplicate) < 0)) {
        strcpy(scan->duplicate, verified.id);
    }
    return 0;
}

int vault_index_duplicate_lookup(const vault_index_t *index, record_store_t *inbox, const char *id,
                                 store_guard_t guard, void *context,
                                 char duplicate[STORE_ID_LENGTH + 1])
{
    int error = vault_index_duplicate(index, id, duplicate);
    if (error != EAGAIN || !inbox) {
        return error;
    }

    store_record_t source;
    error = store_inspect_header(inbox, id, &source);
    if (error) {
        return error;
    }
    char project[CONTRIBUTION_ID_LIMIT + 1], topic[CONTRIBUTION_ID_LIMIT + 1];
    error = vault_record_scope(inbox->provenance, source.provenance_size, project, topic);
    if (error) {
        return error;
    }

    duplicate_scan_t scan = {inbox, &source, project, duplicate, guard, context};
    unsigned offset = 0;
    int more = 0;
    do {
        error = store_list_ids(inbox, offset, STORE_SEARCH_SCAN, find_duplicate_record,
                               duplicate_scan_guard, &scan, &offset, &more);
    } while (!error && more && offset < VAULT_INDEX_SCAN_LIMIT);
    if (error) {
        return error;
    }
    return more ? EAGAIN : 0;
}

static int valid_page(const vault_page_t *page)
{
    return page && contribution_valid_identifier(page->project) &&
           contribution_valid_identifier(page->topic) && contribution_valid_identifier(page->page);
}

static int revision_id(const vault_page_t *page, const char *parent, char *id)
{
    char key[3 * CONTRIBUTION_ID_LIMIT + STORE_ID_LENGTH + 4];
    int size = snprintf(key, sizeof(key), "%s:%s:%s:%s", page->project, page->topic,
                        page->page, parent ? parent : "-");
    char hash[STORE_HASH_LENGTH + 1];
    int error = store_sha256(key, (size_t)size, hash);
    if (!error) {
        memcpy(id, hash, STORE_ID_LENGTH);
        id[STORE_ID_LENGTH] = 0;
    }
    return error;
}

static int page_header(const vault_page_t *page, char *out, size_t capacity)
{
    return snprintf(out, capacity, "{\"schema_version\":1,\"record_type\":\"wiki_revision\","
                    "\"project_id\":\"%s\",\"topic\":\"%s\",\"page_id\":\"%s\",",
                    page->project, page->topic, page->page);
}

static int verify_page(record_store_t *wiki, const vault_page_t *page, const char *id)
{
    store_record_t record;
    int error = store_inspect(wiki, id, &record);
    if (error) {
        return error;
    }
    char header[256];
    size_t size = (size_t)page_header(page, header, sizeof(header));
    return record.provenance_size >= size && memcmp(wiki->provenance, header, size) == 0 ? 0 : EINVAL;
}

int vault_wiki_save(record_store_t *wiki, record_store_t *inbox, const vault_revision_t *revision,
                    store_space_t space, store_guard_t guard, void *context,
                    store_record_t *record, int *replayed)
{
    if (!revision || !valid_page(&revision->page) || !store_valid_id(revision->source_id) ||
        (revision->parent && !store_valid_id(revision->parent))) {
        return EINVAL;
    }
    int error = guard ? guard(context) : 0;
    if (error) {
        return error;
    }
    if (revision->parent) {
        error = verify_page(wiki, &revision->page, revision->parent);
        if (error) {
            return error;
        }
    }
    store_record_t source;
    error = store_inspect(inbox, revision->source_id, &source);
    if (error) {
        return error;
    }
    char project[CONTRIBUTION_ID_LIMIT + 1], topic[CONTRIBUTION_ID_LIMIT + 1];
    error = vault_record_scope(inbox->provenance, source.provenance_size, project, topic);
    if (error) {
        return error;
    }
    if (strcmp(project, revision->page.project) != 0 ||
        (topic[0] && strcmp(topic, revision->page.topic) != 0)) {
        return EINVAL;
    }

    char id[STORE_ID_LENGTH + 1];
    error = revision_id(&revision->page, revision->parent, id);
    if (error) {
        return error;
    }
    char parent[STORE_ID_LENGTH + 3] = "null";
    if (revision->parent) {
        snprintf(parent, sizeof(parent), "\"%s\"", revision->parent);
    }
    char provenance[STORE_PROVENANCE_LIMIT];
    int prefix = page_header(&revision->page, provenance, sizeof(provenance));
    int suffix = snprintf(provenance + prefix, sizeof(provenance) - (size_t)prefix,
                          "\"parent_id\":%s,\"source_id\":\"%s\",\"source_sha256\":\"%s\","
                          "\"verification_state\":\"reported\",\"ingested_at\":null}\n",
                          parent, source.id, source.sha256);
    const store_payload_t payload = {
        .note = revision->body, .size = revision->size,
        .provenance = provenance, .provenance_size = (size_t)(prefix + suffix),
    };
    return store_save_bundle(wiki, id, &payload, space, guard, context, record, replayed);
}

int vault_wiki_head(record_store_t *wiki, const vault_page_t *page, const char *after,
                    store_guard_t guard, void *context,
                    char head[STORE_ID_LENGTH + 1], int *more)
{
    if (!valid_page(page) || (after && !store_valid_id(after))) {
        return EINVAL;
    }
    head[0] = 0;
    *more = 0;
    if (after) {
        int error = verify_page(wiki, page, after);
        if (error) {
            return error;
        }
        strcpy(head, after);
    }
    for (unsigned i = 0; i <= VAULT_WIKI_HOPS; ++i) {
        int error = guard ? guard(context) : 0;
        char child[STORE_ID_LENGTH + 1];
        if (!error) {
            error = revision_id(page, head[0] ? head : NULL, child);
        }
        if (!error) {
            error = verify_page(wiki, page, child);
            if (error == ENOENT) {
                return 0;
            }
        }
        if (error) {
            return error;
        }
        if (i == VAULT_WIKI_HOPS) {
            *more = 1;
        } else {
            strcpy(head, child);
        }
    }
    return 0;
}

int vault_wiki_current(record_store_t *wiki, const char *project, const char *topic,
                       const char *revision, const unsigned char *metadata, size_t size)
{
    char page_id[CONTRIBUTION_ID_LIMIT + 1];
    char prefix[256];
    int written = snprintf(prefix, sizeof(prefix), "{\"schema_version\":1,\"record_type\":\"wiki_revision\","
        "\"project_id\":\"%s\",\"topic\":\"%s\",\"page_id\":\"", project, topic);
    if (written < 0 || (size_t)written >= size || (size_t)written >= sizeof(prefix) ||
        memcmp(metadata, prefix, (size_t)written) != 0) {
        return 0;
    }
    const unsigned char *start = metadata + written;
    const unsigned char *end = memchr(start, '"', size - (size_t)written);
    if (!end || end - start > CONTRIBUTION_ID_LIMIT) {
        return 0;
    }
    size_t length = (size_t)(end - start);
    memcpy(page_id, start, length);
    page_id[length] = 0;
    if (!contribution_valid_identifier(page_id)) {
        return 0;
    }
    const vault_page_t page = {project, topic, page_id};
    char child[STORE_ID_LENGTH + 1];
    int error = revision_id(&page, revision, child);
    if (error) {
        return -error;
    }
    store_record_t next;
    error = store_inspect_header(wiki, child, &next);
    return error == ENOENT ? 1 : error == 0 || error == EILSEQ ? 0 : -error;
}

static int read_link(const char *metadata, const char *field, char *output, int nullable)
{
    const char *start = strstr(metadata, field);
    if (!start) {
        return EILSEQ;
    }
    start += strlen(field);
    if (nullable && strncmp(start, "null,", 5) == 0) {
        output[0] = 0;
        return 0;
    }
    if (*start++ != '"' || strlen(start) <= STORE_ID_LENGTH || start[STORE_ID_LENGTH] != '"') {
        return EILSEQ;
    }
    memcpy(output, start, STORE_ID_LENGTH);
    output[STORE_ID_LENGTH] = 0;
    return store_valid_id(output) ? 0 : EILSEQ;
}

int vault_wiki_evidence_for(record_store_t *inbox, const store_record_t *revision,
                        const unsigned char *metadata, const char *project, const char *topic,
                        const char *expected_source, char source[STORE_ID_LENGTH + 1], char parent[STORE_ID_LENGTH + 1],
                        char date[11])
{
    char text[STORE_PROVENANCE_LIMIT + 1];
    if (revision->provenance_size > STORE_PROVENANCE_LIMIT ||
        memchr(metadata, 0, revision->provenance_size)) {
        return EILSEQ;
    }
    memcpy(text, metadata, revision->provenance_size);
    text[revision->provenance_size] = 0;
    int error = read_link(text, ",\"source_id\":", source, 0);
    if (!error) {
        error = read_link(text, ",\"parent_id\":", parent, 1);
    }
    if (error) {
        return error;
    }
    if (expected_source && strcmp(source, expected_source)) {
        return ENOENT;
    }
    store_record_t record;
    error = store_inspect_header(inbox, source, &record);
    if (error) {
        return error;
    }
    char source_project[CONTRIBUTION_ID_LIMIT + 1], source_topic[CONTRIBUTION_ID_LIMIT + 1];
    error = vault_record_scope(inbox->provenance, record.provenance_size, source_project, source_topic);
    static const char key[] = ",\"source_sha256\":\"";
    const char *hash = strstr(text, key);
    if (error || !hash || strlen(hash += sizeof(key) - 1) <= STORE_HASH_LENGTH ||
        hash[STORE_HASH_LENGTH] != '"' || memcmp(hash, record.sha256, STORE_HASH_LENGTH) != 0 ||
        strcmp(project, source_project) || (source_topic[0] && strcmp(topic, source_topic))) {
        return EILSEQ;
    }
    contribution_evidence_date(inbox->provenance, record.provenance_size, date);
    return store_verify_inspected_body(inbox, &record);
}

int vault_wiki_evidence(record_store_t *inbox, const store_record_t *revision,
                        const unsigned char *metadata, const char *project, const char *topic,
                        char source[STORE_ID_LENGTH + 1], char parent[STORE_ID_LENGTH + 1],
                        char date[11])
{
    return vault_wiki_evidence_for(inbox, revision, metadata, project, topic, NULL,
                                   source, parent, date);
}

typedef struct {
    vector_index_t *index;
    record_store_t *inbox;
    embedding_model_t embed_model;
    store_guard_t guard;
    void *context;
} vector_build_t;

static int vector_build_guard(void *context)
{
    vector_build_t *build = context;
    return build->guard ? build->guard(build->context) : 0;
}

static int vector_build_entry(const store_record_t *record, void *context)
{
    vector_build_t *build = context;
    vector_index_t *index = build->index;

    if (index->count >= VECTOR_INDEX_LIMIT) {
        return ENOBUFS;
    }

    store_record_t full_record;
    int error = store_inspect(build->inbox, record->id, &full_record);
    if (error) {
        return error;
    }

    char project[CONTRIBUTION_ID_LIMIT + 1], topic[CONTRIBUTION_ID_LIMIT + 1];
    error = vault_record_scope(build->inbox->provenance, full_record.provenance_size, project, topic);
    if (error) {
        return error;
    }

    uint8_t trigrams[EMBEDDING_TRIGRAM_BINS] = {0};
    unsigned char body[STORE_NOTE_LIMIT];
    store_record_t body_record;
    error = store_inspect(build->inbox, record->id, &body_record);
    if (error) {
        return error;
    }
    error = store_read(build->inbox, record->id, &body_record, copy_sink, body);
    if (error) {
        return error;
    }
    context_features(body, body_record.size, trigrams);

    vector_t embedding;
    error = embedding_compute_trigrams(&build->embed_model, trigrams, &embedding);
    if (error) {
        return error;
    }

    return vector_index_add(index, record->id, record->sha256, &embedding);
}

int vault_vector_index_rebuild(vector_index_t *index, record_store_t *inbox,
                               store_guard_t guard, void *context)
{
    if (!index || !inbox) {
        return EINVAL;
    }

    index->count = 0;
    index->partial = 0;
    index->valid = 0;
    index->space_version = VECTOR_SPACE_VERSION;
    strncpy(index->space_id, VECTOR_SPACE_ID, sizeof(index->space_id) - 1);

    embedding_model_t embed_model;
    int error = embedding_model_init(&embed_model);
    if (error) {
        return error;
    }

    vector_build_t build = {index, inbox, embed_model, guard, context};

    unsigned next = 0;
    int more = 1;
    do {
        error = store_find_filtered(inbox, NULL, next, NULL, vector_build_entry,
                                    vector_build_guard, &build, &next, &more);
        if (error == ENOBUFS) {
            index->partial = 1;
            error = 0;
            break;
        }
    } while (!error && more && next < VECTOR_INDEX_SCAN_LIMIT);

    if (more) {
        index->partial = 1;
    }
    index->valid = !error;
    return error;
}

int vault_vector_index_duplicate(const vector_index_t *index, const char *id,
                                 char duplicate[STORE_ID_LENGTH + 1])
{
    duplicate[0] = 0;
    if (!index->valid || !store_valid_id(id)) {
        return EINVAL;
    }
    if (!vector_space_compatible(index->space_version, index->space_id)) {
        return EILSEQ;
    }

    const vector_index_entry_t *source = NULL;
    for (unsigned i = 0; i < index->count; ++i) {
        if (strcmp(index->entries[i].id, id) == 0) {
            source = &index->entries[i];
            break;
        }
    }
    if (!source) {
        return index->partial ? EAGAIN : ENOENT;
    }

    for (unsigned i = 0; i < index->count; ++i) {
        const vector_index_entry_t *entry = &index->entries[i];
        if (entry != source && strcmp(entry->hash, source->hash) == 0 &&
            (!duplicate[0] || strcmp(entry->id, duplicate) < 0)) {
            strcpy(duplicate, entry->id);
        }
    }
    return !duplicate[0] && index->partial ? EAGAIN : 0;
}

int vault_vector_index_add(vector_index_t *index, record_store_t *inbox,
                           const char *id, store_guard_t guard, void *context)
{
    (void)guard;
    (void)context;
    if (!index || !inbox || !id) {
        return EINVAL;
    }
    if (!index->valid) {
        return EAGAIN;
    }
    if (!vector_space_compatible(index->space_version, index->space_id)) {
        return EILSEQ;
    }
    if (index->count >= VECTOR_INDEX_LIMIT) {
        return ENOBUFS;
    }

    store_record_t record;
    int error = store_inspect(inbox, id, &record);
    if (error) {
        return error;
    }

    char project[CONTRIBUTION_ID_LIMIT + 1], topic[CONTRIBUTION_ID_LIMIT + 1];
    error = vault_record_scope(inbox->provenance, record.provenance_size, project, topic);
    if (error) {
        return error;
    }

    uint8_t trigrams[EMBEDDING_TRIGRAM_BINS] = {0};
    unsigned char body[STORE_NOTE_LIMIT];
    store_record_t body_record;
    error = store_inspect(inbox, id, &body_record);
    if (error) {
        return error;
    }
    error = store_read(inbox, id, &body_record, copy_sink, body);
    if (error) {
        return error;
    }
    context_features(body, body_record.size, trigrams);

    embedding_model_t embed_model;
    error = embedding_model_init(&embed_model);
    if (error) {
        return error;
    }

    vector_t embedding;
    error = embedding_compute_trigrams(&embed_model, trigrams, &embedding);
    if (error) {
        return error;
    }

    return vector_index_add(index, id, record.sha256, &embedding);
}
