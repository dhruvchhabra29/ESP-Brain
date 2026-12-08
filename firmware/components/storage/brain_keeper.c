#include "brain_keeper.h"

#include <errno.h>
#include <stdio.h>
#include <string.h>

enum job_event { DRAFT, APPROVAL, ARCHIVE, SEMANTIC };

static const char *const states[] = {"queued", "review", "approved", "archived", "duplicate"};

const char *keeper_phase_name(keeper_phase_t phase)
{
    return states[phase];
}

static int journal_key(const char *domain, const char *value, char id[STORE_ID_LENGTH + 1])
{
    char key[192], hash[STORE_HASH_LENGTH + 1];
    int size = snprintf(key, sizeof(key), "%s:%s", domain, value);
    if (size < 0 || (size_t)size >= sizeof(key)) {
        return EINVAL;
    }
    int result = store_sha256(key, (size_t)size, hash);
    if (!result) {
        memcpy(id, hash, STORE_ID_LENGTH);
        id[STORE_ID_LENGTH] = 0;
    }
    return result;
}

static int event_key(enum job_event event, const char *source, char id[STORE_ID_LENGTH + 1])
{
    static const char *const domains[] = {"draft-v1", "approval-v1", "archive-v1", "semantic-v1"};
    return journal_key(domains[event], source, id);
}

static int load_event(keeper_t *keeper, enum job_event event, const char *source, store_record_t *record)
{
    char id[STORE_ID_LENGTH + 1];
    int result = event_key(event, source, id);
    return result ? result : store_inspect(keeper->jobs, id, record);
}

static int load_draft(keeper_t *keeper, const char *source, store_record_t *record)
{
    int result = load_event(keeper, SEMANTIC, source, record);
    return result == ENOENT ? load_event(keeper, DRAFT, source, record) : result;
}

static int save_job(keeper_t *keeper, const char *id, const void *data, size_t size)
{
    store_record_t record;
    int replayed;
    return store_save(keeper->jobs, id, data, size, keeper->space, keeper->guard,
                      keeper->context, &record, &replayed);
}

static int save_event(keeper_t *keeper, enum job_event event, const char *source,
                      const void *data, size_t size)
{
    char id[STORE_ID_LENGTH + 1];
    int result = event_key(event, source, id);
    return result ? result : save_job(keeper, id, data, size);
}

static int verify_source(keeper_t *keeper, const char *source, store_record_t *record,
                         char *project, char *topic)
{
    int result = keeper->guard ? keeper->guard(keeper->context) : 0;
    if (!result) {
        result = store_inspect(keeper->inbox, source, record);
    }
    if (!result) {
        result = vault_record_scope(keeper->inbox->provenance, record->provenance_size, project, topic);
    }
    if (!result && !topic[0]) {
        strcpy(topic, "general");
    }
    return result;
}

static int key_for_evidence(const store_record_t *record, const char *project, const char *topic,
                            char id[STORE_ID_LENGTH + 1])
{
    char scope[2 * CONTRIBUTION_ID_LIMIT + STORE_HASH_LENGTH + 3];
    snprintf(scope, sizeof(scope), "%s:%s:%s", project, topic, record->sha256);
    return journal_key("evidence-v1", scope, id);
}

static int load_status(keeper_t *keeper, const store_record_t *source, const char *project,
                       const char *topic, keeper_status_t *status)
{
    *status = (keeper_status_t){.phase = KEEPER_QUEUED};
    store_record_t record;
    int result = load_draft(keeper, source->id, &record);
    if (result == ENOENT) {
        char key[STORE_ID_LENGTH + 1];
        result = key_for_evidence(source, project, topic, key);
        if (!result) {
            result = store_inspect(keeper->jobs, key, &record);
        }
        if (result == ENOENT) {
            return 0;
        }
        if (!result) {
            char original[STORE_ID_LENGTH + 1];
            if (record.size != STORE_ID_LENGTH) {
                return EILSEQ;
            }
            memcpy(original, keeper->jobs->scratch, STORE_ID_LENGTH);
            original[STORE_ID_LENGTH] = 0;
            if (!store_valid_id(original)) {
                return EILSEQ;
            }
            if (strcmp(original, source->id) != 0) {
                status->phase = KEEPER_DUPLICATE;
            }
        }
        return result;
    }
    if (result) {
        return result;
    }
    status->phase = KEEPER_REVIEW;
    strcpy(status->draft_hash, record.sha256);
    result = load_event(keeper, APPROVAL, source->id, &record);
    if (result == ENOENT) {
        return 0;
    }
    if (result || record.size != STORE_HASH_LENGTH ||
        memcmp(keeper->jobs->scratch, status->draft_hash, STORE_HASH_LENGTH) != 0) {
        return result ? result : EILSEQ;
    }
    status->phase = KEEPER_APPROVED;
    result = load_event(keeper, ARCHIVE, source->id, &record);
    if (result == ENOENT) {
        return 0;
    }
    if (result || record.size != STORE_ID_LENGTH) {
        return result ? result : EILSEQ;
    }
    memcpy(status->revision, keeper->jobs->scratch, STORE_ID_LENGTH);
    result = store_inspect(keeper->wiki, status->revision, &record);
    if (!result && strcmp(record.sha256, status->draft_hash) != 0) {
        result = EILSEQ;
    }
    if (!result) {
        status->phase = KEEPER_ARCHIVED;
    }
    return result;
}

int keeper_status(keeper_t *keeper, const char *source, keeper_status_t *status)
{
    store_record_t record;
    char project[CONTRIBUTION_ID_LIMIT + 1], topic[CONTRIBUTION_ID_LIMIT + 1];
    int result = verify_source(keeper, source, &record, project, topic);
    return result ? result : load_status(keeper, &record, project, topic, status);
}

int keeper_prepare(keeper_t *keeper, const char *source, keeper_status_t *status)
{
    store_record_t record;
    char project[CONTRIBUTION_ID_LIMIT + 1], topic[CONTRIBUTION_ID_LIMIT + 1];
    int result = verify_source(keeper, source, &record, project, topic);
    if (!result) {
        result = load_status(keeper, &record, project, topic, status);
    }
    if (result || status->phase != KEEPER_QUEUED) {
        return result;
    }
    char key[STORE_ID_LENGTH + 1];
    result = key_for_evidence(&record, project, topic, key);
    if (!result) {
        result = save_job(keeper, key, source, STORE_ID_LENGTH);
    }
    if (result) {
        return result;
    }
    char body[KEEPER_DRAFT_LIMIT];
    size_t used = (size_t)snprintf(body, sizeof(body),
        "# Reviewed report excerpt\n\nSource: %s\nSHA-256: %s\n\n"
        "Reported evidence. No independent verification.\n\n", source, record.sha256);
    // Indented lines keep every byte of the excerpt inert as Markdown.
    size_t cursor = 0;
    while (cursor < record.size && used + 80 < sizeof(body)) {
        memcpy(body + used, "    ", 4);
        used += 4;
        for (unsigned column = 0; cursor < record.size && column < 72; ++column) {
            unsigned char ch = keeper->inbox->scratch[cursor++];
            if (ch == '\n') {
                break;
            }
            body[used++] = ch >= 32 && ch <= 126 ? (char)ch : ' ';
        }
        body[used++] = '\n';
    }
    if (cursor < record.size) {
        static const char truncated[] = "\nExcerpt truncated. See original source.\n";
        memcpy(body + used, truncated, sizeof(truncated) - 1);
        used += sizeof(truncated) - 1;
    }
    result = save_event(keeper, DRAFT, source, body, used);
    return result ? result : load_status(keeper, &record, project, topic, status);
}

int keeper_review(keeper_t *keeper, const char *source, store_sink_t sink, void *context)
{
    keeper_status_t status;
    int result = keeper_status(keeper, source, &status);
    if (result || !status.draft_hash[0]) {
        return result ? result : ENOENT;
    }
    store_record_t record;
    result = load_draft(keeper, source, &record);
    return result ? result : sink(keeper->jobs->scratch, record.size, context);
}

int keeper_approve(keeper_t *keeper, const char *source, const char *draft_hash,
                   keeper_status_t *status)
{
    int result = keeper_status(keeper, source, status);
    if (result || !status->draft_hash[0] || strcmp(status->draft_hash, draft_hash) != 0) {
        return result ? result : EINVAL;
    }
    if (status->phase != KEEPER_REVIEW) {
        return 0;
    }
    result = save_event(keeper, APPROVAL, source, draft_hash, STORE_HASH_LENGTH);
    if (!result) {
        status->phase = KEEPER_APPROVED;
    }
    return result;
}

int keeper_apply(keeper_t *keeper, const char *source, keeper_status_t *status)
{
    store_record_t record;
    char project[CONTRIBUTION_ID_LIMIT + 1], topic[CONTRIBUTION_ID_LIMIT + 1];
    int result = verify_source(keeper, source, &record, project, topic);
    if (!result) {
        result = load_status(keeper, &record, project, topic, status);
    }
    if (result || status->phase != KEEPER_APPROVED) {
        return result;
    }
    result = load_draft(keeper, source, &record);
    if (result) {
        return result;
    }
    char page[CONTRIBUTION_ID_LIMIT + 1];
    snprintf(page, sizeof(page), KEEPER_PAGE_PREFIX "%s", source);
    const vault_revision_t revision = {
        .page = {project, topic, page}, .source_id = source,
        .body = keeper->jobs->scratch, .size = record.size,
    };
    int replayed;
    result = vault_wiki_save(keeper->wiki, keeper->inbox, &revision, keeper->space,
                             keeper->guard, keeper->context, &record, &replayed);
    if (!result) {
        result = save_event(keeper, ARCHIVE, source, record.id, STORE_ID_LENGTH);
    }
    if (!result) {
        status->phase = KEEPER_ARCHIVED;
        strcpy(status->revision, record.id);
    }
    return result;
}

static int check_semantic(keeper_t *keeper, const char *source, const char *hash,
                          store_record_t *record, char *project, char *topic)
{
    int result = verify_source(keeper, source, record, project, topic);
    if (result) {
        return result;
    }
    if (strcmp(record->sha256, hash)) {
        return EACCES;
    }
    keeper_status_t status;
    result = load_status(keeper, record, project, topic, &status);
    if (result) {
        return result;
    }
    store_record_t semantic;
    result = load_event(keeper, SEMANTIC, source, &semantic);
    if (result != ENOENT) {
        return result ? result : EALREADY;
    }
    return status.phase == KEEPER_QUEUED || status.phase == KEEPER_REVIEW ? 0 : ECANCELED;
}

static int binding_key(const char *source, const char *binding, const char *draft_hash,
                       char id[STORE_ID_LENGTH + 1])
{
    char tuple[STORE_ID_LENGTH + STORE_HASH_LENGTH * 2 + 3];
    snprintf(tuple, sizeof(tuple), "%s:%s:%s", source, binding, draft_hash);
    return journal_key("semantic-binding-v1", tuple, id);
}

int keeper_evidence(keeper_t *keeper, const char *source, const char *hash, const char *binding,
                    char *output, size_t capacity)
{
    store_record_t record;
    char project[CONTRIBUTION_ID_LIMIT + 1], topic[CONTRIBUTION_ID_LIMIT + 1];
    int result = check_semantic(keeper, source, hash, &record, project, topic);
    if (result == EALREADY && binding) {
        store_record_t semantic, receipt;
        char key[STORE_ID_LENGTH + 1];
        result = load_event(keeper, SEMANTIC, source, &semantic);
        if (!result) {
            result = binding_key(source, binding, semantic.sha256, key);
        }
        if (!result) {
            result = store_inspect(keeper->jobs, key, &receipt);
        }
        if (!result) {
            return receipt.size == STORE_HASH_LENGTH &&
                   memcmp(keeper->jobs->scratch, binding, STORE_HASH_LENGTH) == 0 ? EALREADY : EILSEQ;
        }
        return result == ENOENT ? ECANCELED : result;
    }
    if (result) {
        return result;
    }
    if (record.size >= capacity || memchr(keeper->inbox->scratch, 0, record.size)) {
        return EFBIG;
    }
    memcpy(output, keeper->inbox->scratch, record.size);
    output[record.size] = 0;
    return 0;
}

int keeper_stage_semantic(keeper_t *keeper, const char *source, const char *hash, const char *binding,
                          const char *draft, size_t size)
{
    if (!draft || !size || size > KEEPER_DRAFT_LIMIT) {
        return EINVAL;
    }
    store_record_t record;
    char project[CONTRIBUTION_ID_LIMIT + 1], topic[CONTRIBUTION_ID_LIMIT + 1];
    int result = check_semantic(keeper, source, hash, &record, project, topic);
    char key[STORE_ID_LENGTH + 1];
    if (!result) {
        result = key_for_evidence(&record, project, topic, key);
    }
    if (!result) {
        result = save_job(keeper, key, source, STORE_ID_LENGTH);
    }
    if (!result && binding) {
        char draft_hash[STORE_HASH_LENGTH + 1];
        result = store_sha256(draft, size, draft_hash);
        if (!result) {
            result = binding_key(source, binding, draft_hash, key);
        }
        if (!result) {
            result = save_job(keeper, key, binding, STORE_HASH_LENGTH);
        }
    }
    return result ? result : save_event(keeper, SEMANTIC, source, draft, size);
}
