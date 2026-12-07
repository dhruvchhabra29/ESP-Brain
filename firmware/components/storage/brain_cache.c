#include "brain_cache.h"

#include <errno.h>
#include <stdio.h>
#include <string.h>

static const char header[] = "{\"schema_version\":1,\"record_type\":\"cached_answer\",\"revision\":\"";
static const char digest_field[] = "\",\"revision_sha256\":\"";

static int authorized_revision(record_store_t *wiki, record_store_t *inbox, const char *id,
                               const char *project, store_record_t *revision)
{
    int error = store_inspect_header(wiki, id, revision);
    if (error) {
        return error;
    }
    char actual[CONTRIBUTION_ID_LIMIT + 1], topic[CONTRIBUTION_ID_LIMIT + 1];
    error = vault_record_scope(wiki->provenance, revision->provenance_size, actual, topic);
    if (error || strcmp(project, actual) != 0) {
        return ENOENT;
    }
    char source[STORE_ID_LENGTH + 1], parent[STORE_ID_LENGTH + 1], date[11];
    error = vault_wiki_evidence(inbox, revision, wiki->provenance, actual, topic, source, parent, date);
    if (error) {
        return error == EILSEQ || error == EINVAL ? ENOENT : error;
    }
    int current = vault_wiki_current(wiki, actual, topic, id, wiki->provenance, revision->provenance_size);
    if (current <= 0) {
        return current ? -current : ENOENT;
    }
    // Revalidate the cited revision body before releasing a cached answer.
    return store_inspect(wiki, id, revision);
}

static int valid_model(const char *model)
{
    static const char allowed[] = "abcdefghijklmnopqrstuvwxyzABCDEFGHIJKLMNOPQRSTUVWXYZ0123456789-/_.:";
    size_t size = model ? strnlen(model, 96) : 0;
    return size && size < 96 && strspn(model, allowed) == size;
}

int brain_cache_save(record_store_t *cache, record_store_t *wiki, record_store_t *inbox,
                     const cache_answer_t *answer, store_space_t space, store_guard_t guard,
                     void *context, store_record_t *record, int *replayed)
{
    if (!answer || !contribution_valid_identifier(answer->project) ||
        !contribution_valid_identifier(answer->provider) || !valid_model(answer->model) ||
        (answer->generated && !contribution_valid_date(answer->generated)) ||
        !answer->body || !answer->size || answer->size > CACHE_ANSWER_LIMIT) {
        return EINVAL;
    }
    store_record_t revision;
    int error = authorized_revision(wiki, inbox, answer->revision, answer->project, &revision);
    if (error) {
        return error;
    }
    char metadata[512], generated[13] = "null";
    if (answer->generated) {
        snprintf(generated, sizeof(generated), "\"%s\"", answer->generated);
    }
    int size = snprintf(metadata, sizeof(metadata),
                        "%s%s%s%s\",\"project_id\":\"%s\",\"provider\":\"%s\","
                        "\"model\":\"%s\",\"generated_date\":%s,\"validity\":\"current_revision\"}\n",
                        header, revision.id, digest_field, revision.sha256, answer->project,
                        answer->provider, answer->model, generated);
    if (size <= 0 || (size_t)size >= sizeof(metadata)) {
        return EINVAL;
    }
    char key[2 * (STORE_HASH_LENGTH + 1)];
    error = store_sha256(metadata, (size_t)size, key);
    if (!error) {
        error = store_sha256(answer->body, answer->size, key + STORE_HASH_LENGTH);
    }
    char hash[STORE_HASH_LENGTH + 1];
    if (!error) {
        error = store_sha256(key, 2 * STORE_HASH_LENGTH, hash);
    }
    if (error) {
        return error;
    }
    hash[STORE_ID_LENGTH] = 0;
    store_payload_t payload = {answer->body, answer->size, metadata, (size_t)size};
    return store_save_bundle(cache, hash, &payload, space, guard, context, record, replayed);
}

int brain_cache_read(record_store_t *cache, record_store_t *wiki, record_store_t *inbox,
                     const char *id, const char *project, store_sink_t sink, void *context)
{
    store_record_t record;
    int error = store_inspect_header(cache, id, &record);
    if (error) {
        return error == EILSEQ ? ENOENT : error;
    }
    const unsigned char *meta = cache->provenance;
    const size_t prefix = sizeof(header) - 1, field = sizeof(digest_field) - 1;
    const size_t offset = prefix + STORE_ID_LENGTH + field;
    if (record.provenance_size <= offset + STORE_HASH_LENGTH || record.size > CACHE_ANSWER_LIMIT ||
        memcmp(meta, header, prefix) != 0 || memcmp(meta + prefix + STORE_ID_LENGTH, digest_field, field) != 0) {
        return ENOENT;
    }
    char revision_id[STORE_ID_LENGTH + 1];
    memcpy(revision_id, meta + prefix, STORE_ID_LENGTH);
    revision_id[STORE_ID_LENGTH] = 0;
    store_record_t revision;
    error = authorized_revision(wiki, inbox, revision_id, project, &revision);
    if (error == EINVAL || error == EILSEQ || (!error && memcmp(revision.sha256, meta + offset, STORE_HASH_LENGTH))) {
        return ENOENT;
    }
    return error ? error : store_read(cache, id, &record, sink, context);
}
