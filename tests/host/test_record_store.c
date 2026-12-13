#include "brain_context.h"
#include "brain_cache.h"
#include "brain_guard.h"
#include "brain_health.h"
#include "brain_keeper.h"
#include "contribution.h"
#include "record_store.h"
#include "vault.h"

#include <assert.h>
#include <errno.h>
#include <stdio.h>
#include <stdint.h>
#include <string.h>
#include <sys/stat.h>
#include <unistd.h>

#if defined(_WIN32)
#define ESPBIN_MKDIR(p) mkdir(p)
#else
#define ESPBIN_MKDIR(p) mkdir(p, 0700)
#endif

static const char id[] = "00112233445566778899aabbccddeeff";
static const char partial_id[] = "11111111111111111111111111111111";
static const char note[] = "abc";
static const char sha[] = "ba7816bf8f01cfea414140de5dae2223b00361a396177a9cb410ff61f20015ad";
static record_store_t store;
static store_record_t record;
static int replayed;

typedef struct {
    char bytes[32768];
    size_t length;
} output_t;

static int collect(const void *data, size_t size, void *context)
{
    output_t *out = context;
    assert(out->length + size < sizeof(out->bytes));
    memcpy(out->bytes + out->length, data, size);
    out->length += size;
    out->bytes[out->length] = 0;
    return 0;
}

static int space(uint64_t *available, void *context)
{
    if (context) {
        *available = *(const uint64_t *)context;
    } else {
        *available = UINT64_MAX;
    }
    return 0;
}

static int guard(void *context)
{
    return *(const int *)context;
}

static void create_file(const char *path, const char *contents)
{
    FILE *file = fopen(path, "wb");
    assert(file);
    assert(fwrite(contents, 1, strlen(contents), file) == strlen(contents));
    assert(fclose(file) == 0);
}

static int ample_space(uint64_t *available, void *context)
{
    (void)context;
    *available = 1024 * 1024;
    return 0;
}

static int interrupt_when_present(void *context)
{
    struct stat entry;
    return stat(context, &entry) == 0 ? ENODEV : 0;
}

static void test_interrupted_saves(const char *mount)
{
    static const char during_stage[] = "22222222222222222222222222222222";
    static const char before_commit[] = "33333333333333333333333333333333";
    static const char after_commit[] = "44444444444444444444444444444444";
    char staging[192], marker[192];
    snprintf(staging, sizeof(staging), "%s/faults", mount);
    assert(ESPBIN_MKDIR(staging) == 0);
    assert(store_open(&store, staging) == 0);

    snprintf(marker, sizeof(marker), "%s/%s.pending/manifest.json", store.records, during_stage);
    assert(store_save(&store, during_stage, note, 3, ample_space, interrupt_when_present,
                      marker, &record, &replayed) == ENODEV);
    struct stat entry;
    assert(stat(marker, &entry) == 0);
    snprintf(marker, sizeof(marker), "%s/%s.pending/note.md", store.records, during_stage);
    assert(stat(marker, &entry) == -1 && errno == ENOENT);

    snprintf(marker, sizeof(marker), "%s/%s.pending/note.md", store.records, before_commit);
    assert(store_save(&store, before_commit, note, 3, ample_space, interrupt_when_present,
                      marker, &record, &replayed) == ENODEV);
    output_t output = {0};
    assert(store_read(&store, before_commit, &record, collect, &output) == ENOENT);
    assert(store_save(&store, before_commit, note, 3, ample_space, NULL, NULL,
                      &record, &replayed) == 0);
    assert(replayed && strcmp(record.sha256, sha) == 0);

    snprintf(marker, sizeof(marker), "%s/%s", store.records, after_commit);
    assert(store_save(&store, after_commit, note, 3, ample_space, interrupt_when_present,
                      marker, &record, &replayed) == ENODEV);
    assert(store_save(&store, after_commit, note, 3, ample_space, NULL, NULL,
                      &record, &replayed) == 0);
    assert(replayed && strcmp(record.sha256, sha) == 0);
    assert(store_read(&store, after_commit, &record, collect, &output) == 0);
    assert(output.length == 3 && memcmp(output.bytes, note, 3) == 0);
}

typedef struct {
    char ids[STORE_SEARCH_HITS + 1][STORE_ID_LENGTH + 1];
    unsigned count;
} hits_t;

static int collect_match(const store_record_t *item, void *context)
{
    hits_t *hits = context;
    assert(hits->count < STORE_SEARCH_HITS + 1);
    for (unsigned i = 0; i < hits->count; ++i) {
        assert(strcmp(item->id, hits->ids[i]) != 0);
    }
    strcpy(hits->ids[hits->count++], item->id);
    return 0;
}

static void test_keyword(contribution_t report)
{
    static const char body[] = "Synthetic StOrAgE test";
    report.source = body;
    report.source_size = sizeof(body) - 1;
    char source[24];
    report.source_id = source;
    for (unsigned i = 0; i <= STORE_SEARCH_HITS; ++i) {
        snprintf(source, sizeof(source), "search-%02u", i);
        assert(contribution_save(&store, &report, ample_space, NULL, NULL, &record, &replayed) == 0);
    }

    hits_t hits = {0};
    unsigned next;
    int more;
    assert(store_find_keyword(&store, "storage", 0, collect_match, NULL, &hits, &next, &more) == 0);
    assert(hits.count == STORE_SEARCH_HITS && more);
    assert(store_find_keyword(&store, "storage", next, collect_match, NULL, &hits, &next, &more) == 0);
    assert(hits.count == STORE_SEARCH_HITS + 1 && !more);
    hits.count = 0;
    assert(store_find_keyword(&store, "absent", 0, collect_match, NULL, &hits, &next, &more) == 0);
    assert(hits.count == 0 && !more);
    assert(store_find_keyword(&store, "../invalid", 0, collect_match, NULL, &hits, &next, &more) == EINVAL);
}

static void test_inbox(const char *mount)
{
    static const unsigned char exact[] = {'x', '\r', '\n', 0, 0xff};
    static const char title[] = "Synthetic \"title\" and caf\xc3\xa9";
    contribution_t report = {
        .project_id = "demo-project", .contributor = "test-client", .source_id = "report-01",
        .title = title, .created_at = "2024-02-29T12:00:00Z", .evidence_date = "2024-02-28",
        .source = exact, .source_size = sizeof(exact),
    };
    assert(store_open_inbox(&store, mount) == 0);
    assert(contribution_save(&store, &report, ample_space, NULL, NULL, &record, &replayed) == 0);
    assert(!replayed && record.size == sizeof(exact) && record.provenance_size > 0);
    char saved_id[STORE_ID_LENGTH + 1];
    strcpy(saved_id, record.id);
    assert(contribution_save(&store, &report, ample_space, NULL, NULL, &record, &replayed) == 0);
    assert(replayed && strcmp(saved_id, record.id) == 0);

    output_t output = {0};
    assert(store_open(&store, mount) == 0);
    assert(store_read(&store, saved_id, &record, collect, &output) == ENOENT);
    assert(store_open_inbox(&store, mount) == 0);
    assert(store_read(&store, saved_id, &record, collect, &output) == 0);
    assert(output.length == sizeof(exact) && memcmp(output.bytes, exact, sizeof(exact)) == 0);
    output.length = 0;
    assert(store_read_provenance(&store, saved_id, &record, collect, &output) == 0);
    assert(strstr(output.bytes, "\"verification_state\":\"reported\""));
    assert(strstr(output.bytes, "\"ingested_at\":null"));
    assert(strstr(output.bytes, "Synthetic \\\"title\\\" and caf\xc3\xa9"));

    test_keyword(report);
    report.title = "Changed metadata";
    assert(contribution_save(&store, &report, ample_space, NULL, NULL, &record, &replayed) == EEXIST);
    report.title = "\xed\xa0\x80"; // UTF-8 surrogate, which JSON text must reject.
    assert(contribution_save(&store, &report, ample_space, NULL, NULL, &record, &replayed) == EINVAL);
    report.title = title;
    report.created_at = "2025-02-29T12:00:00Z";
    assert(contribution_save(&store, &report, ample_space, NULL, NULL, &record, &replayed) == EINVAL);
    report.created_at = NULL;
    report.source_id = "../escape";
    assert(contribution_save(&store, &report, ample_space, NULL, NULL, &record, &replayed) == EINVAL);

    char committed[192], pending[192], path[212];
    snprintf(committed, sizeof(committed), "%s/%s", store.records, saved_id);
    snprintf(pending, sizeof(pending), "%s/%s.pending", store.records, saved_id);
    assert(rename(committed, pending) == 0);
    unsigned recovered, retained;
    int stop = 0;
    assert(store_recover(&store, guard, &stop, &recovered, &retained) == 0);
    assert(recovered == 1 && retained == 0);
    snprintf(path, sizeof(path), "%s/provenance.json", committed);
    create_file(path, "{}");
    output.length = 0;
    assert(store_read(&store, saved_id, &record, collect, &output) == EILSEQ);
    assert(store_read_provenance(&store, saved_id, &record, collect, &output) == EILSEQ);
    assert(output.length == 0);
}

static record_store_t wiki;
static vault_index_t index_cache;

static void test_guard(void)
{
    guard_db_t registry = {.version = GUARD_DB_VERSION};
    guard_client_t entry = {.client = "reader", .project = "project-a", .permissions = GUARD_READ};
    char token[GUARD_CREDENTIAL_LENGTH + 1], wrong[STORE_HASH_LENGTH + 1];
    memset(token, 'a', GUARD_CREDENTIAL_LENGTH);
    token[GUARD_CREDENTIAL_LENGTH] = 0;
    assert(guard_digest(token, entry.digest) == 0);
    token[0] = 'b';
    assert(guard_digest(token, wrong) == 0);
    assert(guard_authorize(&registry, "reader", entry.digest, "project-a", GUARD_READ) == EBADF);
    assert(guard_grant(&registry, &entry) == 0 && guard_validate_db(&registry) == 0);
    assert(guard_authorize(&registry, "reader", entry.digest, "project-a", GUARD_READ) == 0);
    assert(guard_authorize(&registry, "reader", wrong, "project-a", GUARD_READ) == EBADF);
    assert(guard_authorize(&registry, "reader", entry.digest, "project-b", GUARD_READ) == EACCES);
    assert(guard_authorize(&registry, "reader", entry.digest, "project-a", GUARD_CONTRIBUTE) == EACCES);
    strcpy(entry.client, "duplicate-client");
    assert(guard_grant(&registry, &entry) == EEXIST);
    strcpy(entry.client, "reader");
    strcpy(entry.digest, wrong);
    assert(guard_grant(&registry, &entry) == 0);
    assert(guard_authorize(&registry, "reader", wrong, "project-a", GUARD_READ) == 0);
    assert(guard_revoke(&registry, "reader") == 0);
    assert(guard_authorize(&registry, "reader", wrong, "project-a", GUARD_READ) == EBADF);
    registry.version = 99;
    assert(guard_validate_db(&registry) == EILSEQ);
}

static int select_project_a(const store_record_t *record, const unsigned char *metadata,
                            size_t size, void *context)
{
    (void)record;
    (void)context;
    char project[CONTRIBUTION_ID_LIMIT + 1], topic[CONTRIBUTION_ID_LIMIT + 1];
    int error = vault_record_scope(metadata, size, project, topic);
    return error ? -error : strcmp(project, "project-a") == 0;
}

static void test_context(const char *mount, const char *initial, const char *latest,
                         const char *preferred, const char *foreign)
{
    static record_store_t checkpoints;
    char text[CONTEXT_MAX_BUDGET + 1], saved[CONTEXT_MAX_BUDGET + 1];
    context_query_t query = {.project = "project-a", .topic = "storage", .json = 1,
                             .budget = CONTEXT_MAX_BUDGET};
    size_t size;
    assert(context_compile(&store, &wiki, &query, NULL, NULL, text, sizeof(text), &size) == 0);
    assert(size == strlen(text) && strstr(text, latest) && !strstr(text, initial) && !strstr(text, foreign));
    assert(strstr(text, "Second draft") && strstr(text, "\"coverage\":\"bounded\""));
    assert(strstr(text, preferred) && strstr(text, "2026-12-06"));
    assert(store_open_checkpoints(&checkpoints, mount) == 0);
    assert(context_checkpoint_latest(&checkpoints, query.project, query.topic, NULL, NULL, &record) == ENOENT);
    assert(context_checkpoint_save(&checkpoints, &query, text, size, ample_space, NULL, NULL,
                                   &record, &replayed) == 0 && !replayed);
    strcpy(saved, text);
    char first[STORE_ID_LENGTH + 1], second[STORE_ID_LENGTH + 1];
    strcpy(first, record.id);
    assert(context_checkpoint_save(&checkpoints, &query, text, size, ample_space, NULL, NULL,
                                   &record, &replayed) == 0 && replayed);
    assert(strcmp(record.id, first) == 0);

    query.history = 1;
    query.json = 0;
    assert(context_compile(&store, &wiki, &query, NULL, NULL, text, sizeof(text), &size) == 0);
    assert(strstr(text, "First draft") && strstr(text, "Second draft") && !strstr(text, foreign));
    assert(context_checkpoint_save(&checkpoints, &query, text, size, ample_space, NULL, NULL,
                                   &record, &replayed) == 0 && !replayed);
    strcpy(second, record.id);
    assert(store_open_checkpoints(&checkpoints, mount) == 0);
    assert(context_checkpoint_latest(&checkpoints, query.project, query.topic, NULL, NULL, &record) == 0);
    assert(strcmp(record.id, second) == 0);
    output_t output = {0};
    assert(store_read_visible(&checkpoints, first, 0, select_project_a, collect, &output) == 0);
    assert(strcmp(saved, output.bytes) == 0);
    assert(context_checkpoint_latest(&checkpoints, "project-b", query.topic, NULL, NULL, &record) == ENOENT);

    query.json = 1;
    query.budget = CONTEXT_MIN_BUDGET;
    assert(context_compile(&store, &wiki, &query, NULL, NULL, text, sizeof(text), &size) == 0);
    assert(size <= CONTEXT_MIN_BUDGET && strstr(text, "\"budget_truncated\":true"));
    query.budget = CONTEXT_MIN_BUDGET - 1;
    assert(context_compile(&store, &wiki, &query, NULL, NULL, text, sizeof(text), &size) == EINVAL);
    query.budget = CONTEXT_MAX_BUDGET;
    query.from_date = "2026-01-01";
    assert(context_compile(&store, &wiki, &query, NULL, NULL, text, sizeof(text), &size) == 0);
    assert(strstr(text, preferred) && !strstr(text, initial) && !strstr(text, latest));
    query.from_date = "2028-02-29";
    assert(context_compile(&store, &wiki, &query, NULL, NULL, text, sizeof(text), &size) == 0);
    assert(strstr(text, "\"sources\":[]"));

    query.from_date = NULL;
    query.topic = "capacity";
    for (unsigned i = 0; i < CONTEXT_CHECKPOINT_LIMIT; ++i) {
        int length = snprintf(text, sizeof(text), "snapshot %u", i);
        assert(context_checkpoint_save(&checkpoints, &query, text, (size_t)length, ample_space,
                                       NULL, NULL, &record, &replayed) == 0 && !replayed);
    }
    strcpy(second, record.id);
    assert(context_checkpoint_save(&checkpoints, &query, "overflow", 8, ample_space,
                                   NULL, NULL, &record, &replayed) == ENOSPC);
    assert(context_checkpoint_latest(&checkpoints, query.project, query.topic, NULL, NULL, &record) == 0);
    assert(strcmp(second, record.id) == 0);
}

static void test_vault(const char *mount)
{
    static const char source[] = "# Bench report\nSynthetic fact about USB storage.\n";
    contribution_t report = {
        .project_id = "project-a", .topic = "storage", .contributor = "fixture",
        .source_id = "report-a", .title = "Bench report", .evidence_date = "2024-02-28",
        .source = source, .source_size = sizeof(source) - 1,
    };
    assert(store_open_inbox(&store, mount) == 0);
    assert(store_open_wiki(&wiki, mount) == 0);
    char first[STORE_ID_LENGTH + 1], second[STORE_ID_LENGTH + 1], other[STORE_ID_LENGTH + 1];
    assert(contribution_save(&store, &report, ample_space, NULL, NULL, &record, &replayed) == 0);
    strcpy(first, record.id);
    report.source_id = "report-b";
    report.evidence_date = "2026-12-06";
    assert(contribution_save(&store, &report, ample_space, NULL, NULL, &record, &replayed) == 0);
    strcpy(second, record.id);
    report.project_id = "project-b";
    assert(contribution_save(&store, &report, ample_space, NULL, NULL, &record, &replayed) == 0);
    strcpy(other, record.id);

    char project[CONTRIBUTION_ID_LIMIT + 1], topic[CONTRIBUTION_ID_LIMIT + 1];
    assert(store_inspect(&store, first, &record) == 0);
    assert(vault_record_scope(store.provenance, record.provenance_size, project, topic) == 0);
    assert(strcmp(project, "project-a") == 0 && strcmp(topic, "storage") == 0);
    assert(vault_index_rebuild(&index_cache, &store, NULL, NULL) == 0);
    assert(index_cache.valid && !index_cache.partial);
    char duplicate[STORE_ID_LENGTH + 1];
    assert(vault_index_duplicate(&index_cache, first, duplicate) == 0);
    assert(strcmp(duplicate, second) == 0);
    assert(vault_index_duplicate(&index_cache, other, duplicate) == 0 && duplicate[0] == 0);
    index_cache.partial = 1;
    assert(vault_index_duplicate_lookup(&index_cache, &store, first, NULL, NULL, duplicate) == 0);
    assert(strcmp(duplicate, second) == 0);
    assert(vault_index_duplicate_lookup(&index_cache, &store, other, NULL, NULL, duplicate) == 0);
    assert(duplicate[0] == 0);
    assert(vault_index_duplicate_lookup(&index_cache, &store,
                                        "ffffffffffffffffffffffffffffffff", NULL, NULL,
                                        duplicate) == ENOENT);
    index_cache.partial = 0;

    vault_revision_t revision = {
        .page = {"project-a", "storage", "overview"}, .source_id = first,
        .body = "First draft", .size = sizeof("First draft") - 1,
    };
    char head[STORE_ID_LENGTH + 1], initial[STORE_ID_LENGTH + 1];
    int more;
    assert(vault_wiki_head(&wiki, &revision.page, NULL, NULL, NULL, head, &more) == 0);
    assert(!head[0] && !more);
    revision.source_id = other;
    assert(vault_wiki_save(&wiki, &store, &revision, ample_space, NULL, NULL,
                          &record, &replayed) == EINVAL);
    revision.source_id = first;
    assert(vault_wiki_save(&wiki, &store, &revision, ample_space, NULL, NULL,
                          &record, &replayed) == 0 && !replayed);
    strcpy(initial, record.id);
    assert(vault_wiki_save(&wiki, &store, &revision, ample_space, NULL, NULL,
                          &record, &replayed) == 0 && replayed);
    revision.body = "Second draft";
    revision.size = sizeof("Second draft") - 1;
    assert(vault_wiki_save(&wiki, &store, &revision, ample_space, NULL, NULL,
                          &record, &replayed) == EEXIST);
    revision.parent = first;
    assert(vault_wiki_save(&wiki, &store, &revision, ample_space, NULL, NULL,
                          &record, &replayed) == ENOENT);
    revision.parent = initial;
    assert(vault_wiki_save(&wiki, &store, &revision, ample_space, NULL, NULL,
                          &record, &replayed) == 0 && !replayed);
    char latest[STORE_ID_LENGTH + 1];
    strcpy(latest, record.id);

    assert(store_open_wiki(&wiki, mount) == 0);
    assert(vault_wiki_head(&wiki, &revision.page, NULL, NULL, NULL, head, &more) == 0);
    assert(!more && strcmp(head, latest) == 0);
    output_t output = {0};
    assert(store_read(&wiki, initial, &record, collect, &output) == 0);
    assert(strcmp(output.bytes, "First draft") == 0);
    output.length = 0;
    assert(store_read_provenance(&wiki, latest, &record, collect, &output) == 0);
    assert(strstr(output.bytes, initial) && strstr(output.bytes, first));
    assert(vault_record_scope(wiki.provenance, record.provenance_size, project, topic) == 0);
    assert(strcmp(project, "project-a") == 0 && strcmp(topic, "storage") == 0);
    test_context(mount, initial, latest, second, other);

    // The out-of-scope body is absent. A protected scan must not try opening it.
    char path[192];
    snprintf(path, sizeof(path), "%s/%s/note.md", store.records, other);
    assert(unlink(path) == 0);
    output.length = 0;
    assert(store_read_visible(&store, other, 0, select_project_a, collect, &output) == ENOENT);
    assert(store_read_visible(&store, other, 1, select_project_a, collect, &output) == ENOENT);
    assert(output.length == 0);
    assert(store_read_visible(&store, first, 0, select_project_a, collect, &output) == 0);
    assert(output.length == sizeof(source) - 1 && memcmp(output.bytes, source, output.length) == 0);
    hits_t protected_hits = {0};
    assert(store_find_visible(&store, "usb", select_project_a, collect_match, NULL, &protected_hits) == 0);
    assert(protected_hits.count == 2);
    create_file(path, source);

    char key[24];
    report.source_id = key;
    for (unsigned i = 0; i < VAULT_INDEX_LIMIT; ++i) {
        snprintf(key, sizeof(key), "partial-%03u", i);
        assert(contribution_save(&store, &report, ample_space, NULL, NULL, &record, &replayed) == 0);
    }
    assert(vault_index_rebuild(&index_cache, &store, NULL, NULL) == 0);
    assert(index_cache.valid && index_cache.partial && index_cache.count == VAULT_INDEX_LIMIT);
    assert(vault_index_duplicate(&index_cache, "ffffffffffffffffffffffffffffffff", duplicate) == EAGAIN);
    hits_t hits = {0};
    unsigned next;
    assert(store_find_keyword(&store, "absent", 0, collect_match, NULL, &hits, &next, &more) == 0);
    assert(hits.count == 0 && next == STORE_SEARCH_SCAN && more);

}

static void test_keeper(const char *mount)
{
    record_store_t inbox, wiki, jobs;
    assert(store_open_inbox(&inbox, mount) == 0);
    assert(store_open_wiki(&wiki, mount) == 0);
    assert(store_open_jobs(&jobs, mount) == 0);
    keeper_t keeper = {&inbox, &wiki, &jobs, ample_space, NULL, NULL};
    const char evidence[] = "<script>untrusted</script>\n# progress evidence";
    contribution_t report = { .project_id = "keeper-test", .topic = "work", .source_id = "first",
        .contributor = "test", .title = "A report", .source = evidence, .source_size = sizeof(evidence) - 1 };
    store_record_t source, second;
    keeper_status_t status;
    assert(contribution_save(&inbox, &report, ample_space, NULL, NULL, &source, &replayed) == 0);
    assert(keeper_status(&keeper, source.id, &status) == 0 && status.phase == KEEPER_QUEUED);
    assert(keeper_prepare(&keeper, source.id, &status) == 0 && status.phase == KEEPER_REVIEW);
    assert(keeper_apply(&keeper, source.id, &status) == 0 && status.phase == KEEPER_REVIEW);
    assert(keeper_approve(&keeper, source.id, sha, &status) == EINVAL);
    output_t draft = {0};
    assert(keeper_review(&keeper, source.id, collect, &draft) == 0);
    assert(strstr(draft.bytes, "\n    <script>untrusted</script>\n"));
    char digest[STORE_HASH_LENGTH + 1];
    assert(store_sha256(draft.bytes, draft.length, digest) == 0);
    assert(keeper_approve(&keeper, source.id, digest, &status) == 0 && status.phase == KEEPER_APPROVED);
    assert(store_open_jobs(&jobs, mount) == 0);
    assert(keeper_status(&keeper, source.id, &status) == 0 && status.phase == KEEPER_APPROVED);
    assert(keeper_apply(&keeper, source.id, &status) == 0 && status.phase == KEEPER_ARCHIVED);
    char revision[STORE_ID_LENGTH + 1];
    strcpy(revision, status.revision);
    assert(keeper_apply(&keeper, source.id, &status) == 0 && strcmp(status.revision, revision) == 0);
    report.source_id = "second";
    assert(contribution_save(&inbox, &report, ample_space, NULL, NULL, &second, &replayed) == 0);
    assert(keeper_prepare(&keeper, second.id, &status) == 0 && status.phase == KEEPER_DUPLICATE);
    report.topic = "other";
    report.source_id = "third";
    assert(contribution_save(&inbox, &report, ample_space, NULL, NULL, &second, &replayed) == 0);
    assert(keeper_prepare(&keeper, second.id, &status) == 0 && status.phase == KEEPER_REVIEW);
    char provider_input[128], offline_digest[STORE_HASH_LENGTH + 1];
    strcpy(offline_digest, status.draft_hash);
    assert(keeper_evidence(&keeper, second.id, sha, NULL, provider_input, sizeof(provider_input)) == EACCES);
    assert(keeper_evidence(&keeper, second.id, second.sha256, NULL, provider_input, 2) == EFBIG);
    assert(keeper_evidence(&keeper, second.id, second.sha256, NULL, provider_input, sizeof(provider_input)) == 0);
    assert(strcmp(provider_input, evidence) == 0);
    static const char semantic[] = "# Synthetic provider review\n";
    assert(keeper_stage_semantic(&keeper, second.id, second.sha256, sha, semantic, sizeof(semantic) - 1) == 0);
    assert(store_open_jobs(&jobs, mount) == 0);
    assert(keeper_evidence(&keeper, second.id, second.sha256, sha, provider_input, sizeof(provider_input)) == EALREADY);
    assert(keeper_evidence(&keeper, second.id, second.sha256, offline_digest,
                           provider_input, sizeof(provider_input)) == ECANCELED);
    assert(keeper_approve(&keeper, second.id, offline_digest, &status) == EINVAL);
    assert(keeper_status(&keeper, second.id, &status) == 0 && status.phase == KEEPER_REVIEW);
    strcpy(digest, status.draft_hash);
    assert(keeper_approve(&keeper, second.id, digest, &status) == 0 && status.phase == KEEPER_APPROVED);
    assert(keeper_stage_semantic(&keeper, second.id, second.sha256, NULL, semantic, sizeof(semantic) - 1) == EALREADY);
    draft.length = 0;
    assert(keeper_review(&keeper, second.id, collect, &draft) == 0 && strcmp(draft.bytes, semantic) == 0);
}

static void test_context_pagination(const char *mount)
{
    record_store_t inbox, wiki;
    assert(store_open_inbox(&inbox, mount) == 0);
    assert(store_open_wiki(&wiki, mount) == 0);
    enum { CORPUS = STORE_SEARCH_SCAN * 5 + 7 };
    char word[24], ids[CORPUS][STORE_ID_LENGTH + 1];
    for (unsigned i = 0; i < CORPUS; ++i) {
        snprintf(word, sizeof(word), "pagination%u", i);
        contribution_t report = {.project_id = "paged-context", .topic = "reports",
            .source_id = word, .contributor = "fixture", .title = "Synthetic report",
            .source = word, .source_size = strlen(word)};
        store_record_t record;
        assert(contribution_save(&inbox, &report, ample_space, NULL, NULL, &record, &replayed) == 0);
        strcpy(ids[i], record.id);
    }
    snprintf(word, sizeof(word), "pagination%u", STORE_SEARCH_SCAN + 3);
    context_query_t query = {.project = "paged-context", .topic = "reports", .keyword = word,
        .budget = 1024, .json = 1};
    char output[1025];
    size_t size;
    assert(context_compile(&inbox, &wiki, &query, NULL, NULL, output, sizeof(output), &size) == 0);
    assert(strstr(output, ids[STORE_SEARCH_SCAN + 3]) && strstr(output, word));
    snprintf(word, sizeof(word), "pagination%u", CORPUS - 1);
    query.keyword = word;
    assert(context_compile(&inbox, &wiki, &query, NULL, NULL, output, sizeof(output), &size) == 0);
    assert(strstr(output, ids[CORPUS - 1]) && strstr(output, word));
    query.project = "foreign";
    assert(context_compile(&inbox, &wiki, &query, NULL, NULL, output, sizeof(output), &size) == 0);
    assert(!strstr(output, ids[CORPUS - 1]) && !strstr(output, word));

    char index_path[192];
    assert(snprintf(index_path, sizeof(index_path), "%s/.search-v1.idx", inbox.records) > 0);
    FILE *index = fopen(index_path, "ab");
    assert(index);
    assert(fwrite("torn", 1, 4, index) == 4 && fclose(index) == 0);
    const char *terms[] = {"pagination166"};
    uint8_t features[128];
    context_features((const unsigned char *)terms[0], strlen(terms[0]), features);
    store_search_hit_t indexed[STORE_SEARCH_INDEX_HITS];
    store_search_stats_t stats;
    unsigned count;
    assert(store_search_index_query(&inbox, "paged-context", "reports", NULL, NULL,
                                   terms, 1, features, NULL, NULL, indexed, &count, &stats) == 0);
    assert(stats.partial && count && strcmp(indexed[0].id, ids[CORPUS - 1]) == 0);

    const char recovered[] = "indexrecoverytoken";
    contribution_t recovery = {.project_id = "paged-context", .topic = "reports",
        .source_id = "index-recovery", .contributor = "fixture", .title = "Index recovery",
        .source = recovered, .source_size = sizeof(recovered) - 1};
    store_record_t recovered_record;
    assert(contribution_save(&inbox, &recovery, ample_space, NULL, NULL,
                             &recovered_record, &replayed) == 0);
    query.project = "paged-context";
    query.keyword = "indexrecoverytoken";
    assert(context_compile(&inbox, &wiki, &query, NULL, NULL, output, sizeof(output), &size) == 0);
    assert(strstr(output, recovered_record.id));

    // Simulate a legacy vault with an incompatible old sidecar. Suspend after
    // a durable batch and leave extra staging bytes from an interrupted write.
    index = fopen(index_path, "wb");
    assert(index && fwrite("old", 1, 3, index) == 3 && fclose(index) == 0);
    store_search_rebuild_t job = {0};
    assert(store_search_rebuild_step(&inbox, &job, NULL, NULL) == 0);
    assert(job.offset && !job.complete);
    unsigned offset = job.offset;
    store_search_rebuild_close(&job);
    char staging[192];
    assert(snprintf(staging, sizeof(staging), "%s.search-v1.stage", inbox.records) > 0);
    index = fopen(staging, "ab");
    assert(index && fwrite("torn", 1, 4, index) == 4 && fclose(index) == 0);
    assert(store_search_rebuild_step(&inbox, &job, NULL, NULL) == 0);
    assert(job.offset == offset && job.walked == offset);
    for (unsigned step = 0; step < CORPUS && !job.complete; ++step) {
        assert(store_search_rebuild_step(&inbox, &job, NULL, NULL) == 0);
    }
    assert(job.complete && job.indexed == CORPUS + 1 && !job.rejected);
    assert(store_search_index_query(&inbox, "paged-context", "reports", NULL, NULL,
                                   terms, 1, features, NULL, NULL, indexed, &count, &stats) == 0);
    assert(stats.entries_read == CORPUS + 1 && !stats.partial);
    assert(count && strcmp(indexed[0].id, ids[CORPUS - 1]) == 0);
    // Removing a canonical synthetic record must hide it even before the
    // stale shortlist entry is replaced by a rebuilt index.
    char deleted[192], moved[192];
    assert(snprintf(deleted, sizeof(deleted), "%s/%s", inbox.records, recovered_record.id) > 0);
    assert(snprintf(moved, sizeof(moved), "%s/moved-report", mount) > 0);
    assert(rename(deleted, moved) == 0);
    assert(context_compile(&inbox, &wiki, &query, NULL, NULL, output, sizeof(output), &size) == 0);
    assert(!strstr(output, recovered_record.id));
    assert(store_search_rebuild_restart(&inbox, &job) == 0);
    for (unsigned step = 0; step < CORPUS && !job.complete; ++step) {
        assert(store_search_rebuild_step(&inbox, &job, NULL, NULL) == 0);
    }
    assert(job.complete && job.indexed == CORPUS && !job.rejected);
    store_search_rebuild_close(&job);
}

static void test_health_cache(const char *mount)
{
    record_store_t inbox, wiki, cache;
    assert(store_open_inbox(&inbox, mount) == 0);
    assert(store_open_wiki(&wiki, mount) == 0);
    assert(store_open_cache(&cache, mount) == 0);
    const contribution_t report = { .project_id = "health", .topic = "testing", .source_id = "old",
        .contributor = "test", .title = "Evidence", .source = "evidence", .source_size = 8,
        .evidence_date = "2024-02-29" };
    store_record_t source, page, cached, next;
    assert(contribution_save(&inbox, &report, ample_space, NULL, NULL, &source, &replayed) == 0);
    vault_revision_t revision = {{"health", "testing", "lint"}, NULL, source.id, "page", 4};
    assert(vault_wiki_save(&wiki, &inbox, &revision, ample_space, NULL, NULL, &page, &replayed) == 0);
    assert(context_valid_hybrid_query("evidence source"));
    assert(!context_valid_hybrid_query("evidence  source"));
    assert(!context_valid_hybrid_query(" a"));
    assert(!context_valid_hybrid_query("a b c d e"));
    char package[1025];
    size_t length;
    const context_query_t hybrid = {.project = "health", .topic = "testing", .keyword = "new evidence",
        .budget = 1024, .json = 1, .rank_mode = CONTEXT_RANK_HYBRID_TRIGRAM};
    assert(context_compile(&inbox, &wiki, &hybrid, NULL, NULL, package, sizeof(package), &length) == 0);
    assert(strstr(package, "hybrid-trigram-v1") && strstr(package, source.id));
    context_query_t exact = {.project = "health", .topic = "testing", .source_id = source.id,
        .budget = 1024, .json = 1};
    assert(context_compile(&inbox, &wiki, &exact, NULL, NULL, package, sizeof(package), &length) == 0);
    assert(strstr(package, "exact-source-lineage") && strstr(package, source.id) &&
           strstr(package, page.id));
    exact.project = "foreign";
    assert(context_compile(&inbox, &wiki, &exact, NULL, NULL, package, sizeof(package), &length) == ENOENT);
    exact.project = "health";
    exact.from_date = "2024-03-01";
    assert(context_compile(&inbox, &wiki, &exact, NULL, NULL, package, sizeof(package), &length) == ENOENT);
    exact.keyword = "evidence";
    assert(context_compile(&inbox, &wiki, &exact, NULL, NULL, package, sizeof(package), &length) == EINVAL);
    keeper_t keeper = {&inbox, &wiki, NULL, ample_space, NULL, NULL};
    brain_health_t health;
    assert(brain_health_scan(&keeper, 1, 0, "2024-04-30", 60, &health) == 0);
    assert(health.checked == 1 && health.stale == 1 && !health.broken && !health.unknown_time);
    assert(brain_health_scan(&keeper, 1, 0, "2024-04-29", 60, &health) == 0 && !health.stale);
    assert(brain_health_scan(&keeper, 1, 0, NULL, 60, &health) == 0 && health.unknown_time == 1);
    const cache_answer_t answer = {"health", page.id, "mock", "mock/model", "2024-04-30", "answer", 6};
    assert(brain_cache_save(&cache, &wiki, &inbox, &answer, ample_space, NULL, NULL, &cached, &replayed) == 0);
    output_t out = {0};
    assert(brain_cache_read(&cache, &wiki, &inbox, cached.id, "other", collect, &out) == ENOENT && !out.length);
    assert(brain_cache_read(&cache, &wiki, &inbox, cached.id, "health", collect, &out) == 0);
    assert(out.length == 6 && memcmp(out.bytes, "answer", 6) == 0);
    revision.parent = page.id;
    revision.body = "next";
    assert(vault_wiki_save(&wiki, &inbox, &revision, ample_space, NULL, NULL, &next, &replayed) == 0);
    out.length = 0;
    assert(brain_cache_read(&cache, &wiki, &inbox, cached.id, "health", collect, &out) == ENOENT && !out.length);
    char source_path[224];
    snprintf(source_path, sizeof(source_path), "%s/%s/note.md", inbox.records, source.id);
    create_file(source_path, "changed!");
    assert(brain_health_scan(&keeper, 1, 0, "2024-04-30", 60, &health) == 0 && health.broken == 2);
}

static void test_recovery_step(const char *mount)
{
    static const char title[] = "Recovery step";
    contribution_t report = {
        .project_id = "recovery-project", .topic = "records",
        .contributor = "test-client", .source_id = "recovery-01",
        .title = title, .created_at = "2024-03-01T12:00:00Z",
        .source = note, .source_size = sizeof(note) - 1,
    };
    store_record_t saved = {0};
    int replayed = 0;
    assert(store_open_inbox(&store, mount) == 0);
    assert(contribution_save(&store, &report, ample_space, NULL, NULL, &saved, &replayed) == 0);
    assert(!replayed);

    // Simulate an interrupted commit: the record is staged as .pending but never promoted.
    char committed[192], pending[192];
    snprintf(committed, sizeof(committed), "%s/%s", store.records, saved.id);
    snprintf(pending, sizeof(pending), "%s/%s.pending", store.records, saved.id);
    assert(rename(committed, pending) == 0);
    assert(store_read(&store, saved.id, &record, collect, NULL) == ENOENT);

    // Incremental recovery: each step is bounded (RECOVERY_BATCH), cursor-checkpointed so a
    // reboot resumes where it left off instead of rescanning (and timing out) from scratch.
    store_recovery_t job = {0};
    int stop = 0;
    unsigned steps = 0;
    for (;;) {
        assert(steps++ < 10000);
        int error = store_recovery_step(&store, &job, guard, &stop);
        assert(error == 0);
        if (job.complete) {
            break;
        }
    }
    // Record promoted back; readable again with identical content.
    output_t output = {0};
    assert(store_read(&store, saved.id, &record, collect, &output) == 0);
    assert(output.length == sizeof(note) - 1 &&
           memcmp(output.bytes, note, sizeof(note) - 1) == 0);

    // Idempotent: re-stepping a completed job is a no-op.
    assert(store_recovery_step(&store, &job, guard, &stop) == 0);
    assert(job.complete);
    store_recovery_close(&job);
    puts("record_store: recovery step test passed");
}

static int recovery_guard_count;
static int recovery_counting_guard(void *context)
{
    (void)context;
    recovery_guard_count++;
    if (recovery_guard_count > 2) {
        return ENODEV;
    }
    return 0;
}

static void test_recovery_multiple_pending(const char *mount)
{
    static const char title[] = "Multi pending";
    static const char ids[3][STORE_ID_LENGTH + 1] = {
        "aaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaa",
        "bbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbb",
        "cccccccccccccccccccccccccccccccc",
    };
    store_record_t saved[3] = {0};
    int replayed = 0;
    assert(store_open_inbox(&store, mount) == 0);
    for (unsigned i = 0; i < 3; ++i) {
        contribution_t report = {
            .project_id = "multi-project", .topic = "records",
            .contributor = "test-client", .source_id = ids[i],
            .title = title, .created_at = "2024-03-01T12:00:00Z",
            .source = note, .source_size = sizeof(note) - 1,
        };
        assert(contribution_save(&store, &report, ample_space, NULL, NULL,
                                 &saved[i], &replayed) == 0);
        assert(!replayed);
        char committed[192], pending[192];
        snprintf(committed, sizeof(committed), "%s/%s", store.records, saved[i].id);
        snprintf(pending, sizeof(pending), "%s/%s.pending", store.records, saved[i].id);
        assert(rename(committed, pending) == 0);
        assert(store_read(&store, saved[i].id, &record, collect, NULL) == ENOENT);
    }

    // All three .pending records recovered by bounded incremental steps.
    store_recovery_t job = {0};
    int stop = 0;
    unsigned steps = 0;
    for (;;) {
        assert(steps++ < 10000);
        int error = store_recovery_step(&store, &job, guard, &stop);
        assert(error == 0);
        if (job.complete) {
            break;
        }
    }
    for (unsigned i = 0; i < 3; ++i) {
        output_t output = {0};
        assert(store_read(&store, saved[i].id, &record, collect, &output) == 0);
        assert(output.length == sizeof(note) - 1 &&
               memcmp(output.bytes, note, sizeof(note) - 1) == 0);
    }
    store_recovery_close(&job);
    puts("record_store: recovery multiple pending test passed");
}

static void test_recovery_interrupt_and_resume(const char *mount)
{
    static const char title[] = "Interrupt resume";
    contribution_t report = {
        .project_id = "interrupt-project", .topic = "records",
        .contributor = "test-client", .source_id = "interrupt-01",
        .title = title, .created_at = "2024-03-01T12:00:00Z",
        .source = note, .source_size = sizeof(note) - 1,
    };
    store_record_t saved = {0};
    int replayed = 0;
    assert(store_open_inbox(&store, mount) == 0);
    assert(contribution_save(&store, &report, ample_space, NULL, NULL, &saved, &replayed) == 0);
    assert(!replayed);
    char committed[192], pending[192];
    snprintf(committed, sizeof(committed), "%s/%s", store.records, saved.id);
    snprintf(pending, sizeof(pending), "%s/%s.pending", store.records, saved.id);
    assert(rename(committed, pending) == 0);

    // First job: interrupted by guard after a few entries, cursor saved on disk.
    store_recovery_t job1 = {0};
    recovery_guard_count = 0;
    int stop = 0;
    int error = store_recovery_step(&store, &job1, recovery_counting_guard, &stop);
    assert(error == ENODEV); // interrupted by guard
    assert(!job1.complete);
    store_recovery_close(&job1);

    // Simulate reboot: new job reads the persisted cursor and resumes.
    store_recovery_t job2 = {0};
    unsigned steps = 0;
    for (;;) {
        assert(steps++ < 10000);
        error = store_recovery_step(&store, &job2, guard, &stop);
        assert(error == 0);
        if (job2.complete) {
            break;
        }
    }
    output_t output = {0};
    assert(store_read(&store, saved.id, &record, collect, &output) == 0);
    assert(output.length == sizeof(note) - 1 &&
           memcmp(output.bytes, note, sizeof(note) - 1) == 0);
    store_recovery_close(&job2);
    puts("record_store: recovery interrupt and resume test passed");
}

static void test_recovery_no_pending(const char *mount)
{
    assert(store_open_inbox(&store, mount) == 0);
    // No .pending records: recovery completes within bounded steps.
    store_recovery_t job = {0};
    int stop = 0;
    unsigned steps = 0;
    for (;;) {
        assert(steps++ < 10000);
        int error = store_recovery_step(&store, &job, guard, &stop);
        assert(error == 0);
        if (job.complete) {
            break;
        }
    }
    store_recovery_close(&job);
    puts("record_store: recovery no pending test passed");
}

static void test_index_failure_during_save(const char *mount)
{
    static const char title[] = "Index failure during save";
    contribution_t report = {
        .project_id = "index-test", .topic = "records",
        .contributor = "test-client", .source_id = "index-01",
        .title = title, .created_at = "2024-03-01T12:00:00Z",
        .source = note, .source_size = sizeof(note) - 1,
    };
    store_record_t saved1, saved2;
    int replayed = 0;

    assert(store_open_inbox(&store, mount) == 0);

    // Save first record successfully (index entry added).
    assert(contribution_save(&store, &report, ample_space, NULL, NULL,
                             &saved1, &replayed) == 0);
    assert(!replayed);

    // Corrupt the index file (simulating a torn write or crash).
    char index_path[256];
    assert(snprintf(index_path, sizeof(index_path), "%s/.search-v1.idx",
                    store.records) > 0);
    FILE *index = fopen(index_path, "wb");
    assert(index);
    assert(fwrite("torn", 1, 4, index) == 4 && fclose(index) == 0);

    // Save second record: store_save_bundle succeeds (data persisted),
    // but store_search_index_add fails due to corrupted index.
    // contribution_save returns the index error even though data is safe.
    report.source_id = "index-02";
    int result = contribution_save(&store, &report, ample_space, NULL, NULL,
                                   &saved2, &replayed);
    assert(result != 0); // index update reported as failure
    assert(!replayed);   // not a replay - new record

    // Verify the second record IS still persisted despite index failure.
    output_t output = {0};
    assert(store_read(&store, saved2.id, &record, collect, &output) == 0);
    assert(output.length == sizeof(note) - 1 &&
           memcmp(output.bytes, note, sizeof(note) - 1) == 0);

    // First record is also still readable.
    output.length = 0;
    assert(store_read(&store, saved1.id, &record, collect, &output) == 0);
    assert(output.length == sizeof(note) - 1);

    // Rebuild the index after corruption.
    store_search_rebuild_t job = {0};
    assert(store_search_rebuild_restart(&store, &job) == 0);
    unsigned steps = 0;
    for (;;) {
        assert(steps++ < 10000);
        assert(store_search_rebuild_step(&store, &job, NULL, NULL) == 0);
        if (job.complete) {
            break;
        }
    }
    assert(job.complete);
    assert(job.indexed >= 1);
    store_search_rebuild_close(&job);

    // Verify both records are individually readable (data not lost).
    output.length = 0;
    assert(store_read(&store, saved1.id, &record, collect, &output) == 0);
    assert(output.length == sizeof(note) - 1 &&
           memcmp(output.bytes, note, sizeof(note) - 1) == 0);
    output.length = 0;
    assert(store_read(&store, saved2.id, &record, collect, &output) == 0);
    assert(output.length == sizeof(note) - 1 &&
           memcmp(output.bytes, note, sizeof(note) - 1) == 0);

    puts("record_store: index failure during save test passed");
}

int main(int argc, char **argv)
{
    assert(argc == 2);
    uint64_t free_bytes = STORE_HEADROOM;
    assert(store_open(&store, argv[1]) == 0);
    assert(store_save(&store, id, note, 3, space, NULL, &free_bytes, &record, &replayed) == ENOSPC);
    assert(store_read(&store, id, &record, collect, NULL) == ENOENT);
    free_bytes = 1024 * 1024 * 1024;
    assert(store_save(&store, "../bad", note, 3, space, NULL, &free_bytes, &record, &replayed) == EINVAL);
    assert(store_save(&store, id, note, STORE_NOTE_LIMIT + 1, space, NULL, &free_bytes, &record, &replayed) == EINVAL);
    assert(store_save(&store, id, note, 3, space, NULL, &free_bytes, &record, &replayed) == 0);
    assert(!replayed && record.size == 3 && strcmp(record.sha256, sha) == 0);
    assert(store_save(&store, id, note, 3, space, NULL, &free_bytes, &record, &replayed) == 0);
    assert(replayed);
    assert(store_save(&store, id, "bad", 3, space, NULL, &free_bytes, &record, &replayed) == EEXIST);

    memset(&store, 0, sizeof(store));
    assert(store_open(&store, argv[1]) == 0);
    output_t output = {0};
    assert(store_read(&store, id, &record, collect, &output) == 0);
    assert(output.length == 3 && memcmp(output.bytes, note, 3) == 0);

    char committed[192], pending[192], partial[192], path[212];
    snprintf(committed, sizeof(committed), "%s/%s", store.records, id);
    snprintf(pending, sizeof(pending), "%s/%s.pending", store.records, id);
    snprintf(partial, sizeof(partial), "%s/%s.pending", store.records, partial_id);
    assert(rename(committed, pending) == 0);
    assert(ESPBIN_MKDIR(partial) == 0);
    snprintf(path, sizeof(path), "%s/note.md", partial);
    create_file(path, "partial bytes");
    assert(store_read(&store, id, &record, collect, &output) == ENOENT);
    unsigned recovered, retained;
    int stop = ENODEV;
    assert(store_recover(&store, guard, &stop, &recovered, &retained) == ENODEV);
    stop = 0;
    assert(store_recover(&store, guard, &stop, &recovered, &retained) == 0);
    assert(recovered == 1 && retained >= 1);
    assert(store_save(&store, partial_id, note, 3, space, NULL, &free_bytes, &record, &replayed) == EILSEQ);
    struct stat evidence;
    assert(stat(path, &evidence) == 0 && evidence.st_size == 13);

    unsigned next;
    int more;
    output.length = 0;
    assert(store_export(&store, 0, collect, NULL, &output, &next, &more) == 0);
    assert(next == 1 && !more && strstr(output.bytes, sha) && strstr(output.bytes, "\nabc\n"));

    for (unsigned i = 0; i < STORE_EXPORT_PAGE; ++i) {
        char key[STORE_ID_LENGTH + 1];
        snprintf(key, sizeof(key), "%032x", i + 1);
        assert(store_save(&store, key, note, 3, space, NULL, &free_bytes, &record, &replayed) == 0);
    }
    output.length = 0;
    assert(store_export(&store, 0, collect, NULL, &output, &next, &more) == 0);
    assert(next == STORE_EXPORT_PAGE && more);
    output.length = 0;
    assert(store_export(&store, next, collect, NULL, &output, &next, &more) == 0);
    assert(next == STORE_EXPORT_PAGE + 1 && !more);

    snprintf(path, sizeof(path), "%s/note.md", committed);
    create_file(path, "bad");
    output.length = 0;
    assert(store_read(&store, id, &record, collect, &output) == EILSEQ);
    assert(output.length == 0);
    assert(store_save(&store, id, note, 3, space, NULL, &free_bytes, &record, &replayed) == EILSEQ);
    test_interrupted_saves(argv[1]);
    test_inbox(argv[1]);
    test_recovery_step(argv[1]);
    test_recovery_multiple_pending(argv[1]);
    test_recovery_interrupt_and_resume(argv[1]);
    test_recovery_no_pending(argv[1]);
    test_index_failure_during_save(argv[1]);
    char vault_mount[192];
    snprintf(vault_mount, sizeof(vault_mount), "%s/vault", argv[1]);
    assert(ESPBIN_MKDIR(vault_mount) == 0);
    test_vault(vault_mount);
    test_keeper(vault_mount);
    char health_mount[192];
    snprintf(health_mount, sizeof(health_mount), "%s/health", argv[1]);
    assert(ESPBIN_MKDIR(health_mount) == 0);
    test_health_cache(health_mount);
    char paged_mount[192];
    snprintf(paged_mount, sizeof(paged_mount), "%s/paged", argv[1]);
    assert(ESPBIN_MKDIR(paged_mount) == 0);
    test_context_pagination(paged_mount);
    test_guard();
    puts("record_store: journal, vault, guard, context, checkpoints, keeper, health, cache, and vector tests passed");
}
