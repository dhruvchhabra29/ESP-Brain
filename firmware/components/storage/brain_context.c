#include "brain_context.h"

#include <errno.h>
#include <math.h>
#include <stdio.h>
#include <string.h>

#include "contribution.h"
#include "vault.h"
#include "brain_vector.h"
#include "brain_embedding.h"
#ifdef ESP_PLATFORM
#include "esp_heap_caps.h"
#include "esp_log.h"
#include "esp_timer.h"
#endif

#define CONTEXT_SOURCES 6
#define EXCERPT_LIMIT 160
#define TRIGRAM_BINS 128
#define HYBRID_TERMS 4
// Keep broad scans bounded to the measured storage-worker latency budget.
// Keyword uses search index (hit_limit=6). Hybrid/vector use list scan.
// Hybrid: 3 pages (96 entries) for deadline margin; vector: 4 pages (128) for recall.
#define CONTEXT_SCAN_PAGES_HYBRID 3
#define CONTEXT_SCAN_PAGES_VECTOR 4

typedef struct {
    char id[STORE_ID_LENGTH + 1];
    char hash[STORE_HASH_LENGTH + 1];
    char date[11];
    char excerpt[EXCERPT_LIMIT + 1];
    unsigned score;
    int wiki;
    int16_t vector_score;
} candidate_t;

typedef struct {
    const context_query_t *query;
    record_store_t *collection;
    record_store_t *inbox;
    store_guard_t guard;
    void *context;
    candidate_t candidates[CONTEXT_SOURCES];
    unsigned count;
    int wiki;
    char date[11];
    uint8_t trigrams[TRIGRAM_BINS];
    char terms[HYBRID_TERMS][CONTEXT_HYBRID_QUERY_LIMIT + 1];
    unsigned term_count;
    embedding_model_t embed_model;
    vector_t query_vector;
    int has_query_vector;
    vector_index_t *vector_index;
    context_rank_mode_t effective_rank_mode;
    int indexed_candidates;
    store_search_stats_t search_stats;
    unsigned candidates_checked;
    unsigned body_records_read;
    size_t body_bytes_read;
    uint64_t index_elapsed_us;
    uint64_t verify_elapsed_us;
    uint64_t wiki_elapsed_us;
    unsigned wiki_files;
} scan_t;

static int eligible(const store_record_t *record, const unsigned char *metadata,
                    size_t size, void *context)
{
    scan_t *scan = context;
    const context_query_t *query = scan->query;
    char project[CONTRIBUTION_ID_LIMIT + 1], topic[CONTRIBUTION_ID_LIMIT + 1];
    if (vault_record_scope(metadata, size, project, topic) || strcmp(project, query->project) != 0 ||
        (query->topic && strcmp(topic, query->topic) != 0)) {
        return 0;
    }
    if (scan->wiki) {
        char source[STORE_ID_LENGTH + 1], parent[STORE_ID_LENGTH + 1];
        int error = vault_wiki_evidence_for(scan->inbox, record, metadata, project, topic,
                                            query->source_id, source, parent, scan->date);
        if (error) {
            return error == ENOENT || error == EILSEQ || error == EINVAL ? 0 : -error;
        }
    } else {
        contribution_evidence_date(metadata, size, scan->date);
    }
    if (query->from_date || query->to_date) {
        if (!scan->date[0] || (query->from_date && strcmp(scan->date, query->from_date) < 0) ||
            (query->to_date && strcmp(scan->date, query->to_date) > 0)) {
            return 0;
        }
    }
    return scan->wiki && !query->history
        ? vault_wiki_current(scan->collection, project, topic, record->id, metadata, size) : 1;
}

static int scan_guard(void *context)
{
    const scan_t *scan = context;
    return scan->guard ? scan->guard(scan->context) : 0;
}

static unsigned char lower_ascii(unsigned char value)
{
    return value >= 'A' && value <= 'Z' ? value + ('a' - 'A') : value;
}

static int term_character(unsigned char value)
{
    value = lower_ascii(value);
    return (value >= 'a' && value <= 'z') || (value >= '0' && value <= '9') || value == '-' || value == '_';
}

int context_valid_hybrid_query(const char *query)
{
    if (!query || !*query || strnlen(query, CONTEXT_HYBRID_QUERY_LIMIT + 1) > CONTEXT_HYBRID_QUERY_LIMIT) {
        return 0;
    }
    unsigned terms = 1;
    for (const char *at = query; *at; ++at) {
        if (*at == ' ' && at != query && term_character((unsigned char)at[1])) {
            if (++terms > HYBRID_TERMS) {
                return 0;
            }
        } else if (!term_character((unsigned char)*at)) {
            return 0;
        }
    }
    return 1;
}

int context_valid_vector_query(const char *query)
{
    if (!query || !*query) {
        return 0;
    }
    if (strnlen(query, EMBEDDING_MAX_INPUT + 1) > EMBEDDING_MAX_INPUT) {
        return 0;
    }
    return 1;
}

static void features(const unsigned char *text, size_t size, uint8_t bins[TRIGRAM_BINS])
{
    unsigned first = ' ', second = ' ';
    for (size_t i = 0; i <= size; ++i) {
        unsigned current = i < size && term_character(text[i]) ? lower_ascii(text[i]) : ' ';
        if (current == ' ' && second == ' ') {
            continue;
        }
        unsigned bucket = (first * 109 + second * 43 + current * 31) % TRIGRAM_BINS;
        if (bins[bucket] < 4) {
            ++bins[bucket];
        }
        first = second;
        second = current;
    }
}

static void parse_hybrid_terms(scan_t *scan)
{
    const char *query = scan->query->keyword;
    features((const unsigned char *)query, strlen(query), scan->trigrams);
    const char *from = query;
    do {
        size_t size = strcspn(from, " ");
        if (size && scan->term_count < HYBRID_TERMS) {
            if (size >= sizeof(scan->terms[0])) {
                size = sizeof(scan->terms[0]) - 1;
            }
            memcpy(scan->terms[scan->term_count], from, size);
            scan->terms[scan->term_count++][size] = 0;
        }
        from += size;
    } while (*from++);
}

static void extract(const unsigned char *body, size_t size, const char *keyword, candidate_t *item)
{
    size_t start = 0;
    unsigned hits = 0;
    if (keyword) {
        size_t length = strlen(keyword);
        for (size_t pos = 0; pos + length <= size && hits < 255; ++pos) {
            size_t i = 0;
            while (i < length && lower_ascii(body[pos + i]) == lower_ascii((unsigned char)keyword[i])) {
                ++i;
            }
            if (i == length) {
                if (hits++ == 0 && pos > 32) {
                    start = pos - 32;
                }
                pos += length - 1;
            }
        }
    }
    item->score = hits * 2 + (unsigned)item->wiki;
    size_t length = size - start;
    if (length > EXCERPT_LIMIT) {
        length = EXCERPT_LIMIT;
    }
    for (size_t i = 0; i < length; ++i) {
        unsigned char byte = body[start + i];
        item->excerpt[i] = byte >= 32 && byte <= 126 ? (char)byte : byte < 32 ? '?' : '?';
    }
    item->excerpt[length] = 0;
}

static int ranked_before(const candidate_t *left, const candidate_t *right)
{
    if (left->score != right->score) {
        return left->score > right->score;
    }
    int chronological = strcmp(left->date, right->date);
    return chronological ? chronological > 0 : strcmp(left->id, right->id) < 0;
}

static unsigned hybrid_trigram_rank(const scan_t *scan, const unsigned char *body, size_t size, const char **excerpt)
{
    unsigned lexical = 0;
    for (unsigned i = 0; i < scan->term_count; ++i) {
        candidate_t item = {0};
        extract(body, size, scan->terms[i], &item);
        if (item.score) {
            if (!lexical) {
                *excerpt = scan->terms[i];
            }
            lexical += 256 + (item.score > 32 ? 32 : item.score);
        }
    }
    uint8_t bins[TRIGRAM_BINS] = {0};
    features(body, size, bins);
    unsigned overlap = 0, union_count = 0;
    for (unsigned i = 0; i < TRIGRAM_BINS; ++i) {
        unsigned a = scan->trigrams[i], b = bins[i];
        overlap += a < b ? a : b;
        union_count += a > b ? a : b;
    }
    unsigned similarity = union_count ? overlap * 256 / union_count : 0;
    return lexical || similarity >= 24 ? lexical + similarity : 0;
}

static int hybrid_vector_rank(scan_t *scan, const unsigned char *body, size_t size, candidate_t *entry)
{
    if (!scan->has_query_vector || !scan->vector_index) {
        return 0;
    }

    uint8_t body_trigrams[TRIGRAM_BINS] = {0};
    features(body, size, body_trigrams);

    vector_t body_vector;
    int error = embedding_compute_trigrams(&scan->embed_model, body_trigrams, &body_vector);
    if (error) {
        return 0;
    }

    int16_t similarity;
    error = vector_cosine_similarity(&scan->query_vector, &body_vector, &similarity);
    if (error || similarity < VECTOR_SIMILARITY_THRESHOLD) {
        return 0;
    }

    entry->vector_score = similarity;
    return 1;
}

static int collect_candidate(const store_record_t *record, void *context)
{
    scan_t *scan = context;
    candidate_t entry = {.wiki = scan->wiki};
    strcpy(entry.id, record->id);
    strcpy(entry.hash, record->sha256);
    strcpy(entry.date, scan->date);
    entry.vector_score = 0;

    const char *excerpt = scan->query->keyword;
    unsigned score = 0;

    if (scan->query->rank_mode == CONTEXT_RANK_HYBRID_TRIGRAM) {
        score = hybrid_trigram_rank(scan, scan->collection->scratch, record->size, &excerpt);
        if (!score) {
            return 0;
        }
        extract(scan->collection->scratch, record->size, excerpt, &entry);
        entry.score = score * 2 + (unsigned)entry.wiki;
    } else if (scan->query->rank_mode == CONTEXT_RANK_HYBRID_VECTOR) {
        score = hybrid_trigram_rank(scan, scan->collection->scratch, record->size, &excerpt);
        if (!score) {
            return 0;
        }
        extract(scan->collection->scratch, record->size, excerpt, &entry);
        entry.score = score * 2 + (unsigned)entry.wiki;
        hybrid_vector_rank(scan, scan->collection->scratch, record->size, &entry);
    } else {
        extract(scan->collection->scratch, record->size, excerpt, &entry);
        if (scan->query->keyword && !entry.score) {
            return 0;
        }
    }

    unsigned count = scan->count;
    for (unsigned i = 0; i < count; ++i) {
        if (strcmp(entry.hash, scan->candidates[i].hash) == 0) {
            if (!ranked_before(&entry, &scan->candidates[i])) {
                return 0;
            }
            memmove(&scan->candidates[i], &scan->candidates[i + 1],
                    (count - i - 1) * sizeof(entry));
            --count;
            break;
        }
    }
    unsigned position = 0;
    while (position < count && !ranked_before(&entry, &scan->candidates[position])) {
        ++position;
    }
    if (position < CONTEXT_SOURCES) {
        if (count == CONTEXT_SOURCES) {
            --count;
        }
        memmove(&scan->candidates[position + 1], &scan->candidates[position],
                (count - position) * sizeof(entry));
        scan->candidates[position] = entry;
        scan->count = count + 1;
    }
    return 0;
}

static int context_candidate(const store_record_t *entry, void *context)
{
    scan_t *scan = context;
    store_record_t record;
    int error = store_inspect_header(scan->collection, entry->id, &record);
    if (error) {
        return error == ENOENT || error == EILSEQ ? 0 : error;
    }
    ++scan->candidates_checked;
    int selected = eligible(&record, scan->collection->provenance, record.provenance_size, scan);
    if (selected <= 0) {
        return -selected;
    }
#ifdef ESP_PLATFORM
    int64_t verify_started = esp_timer_get_time();
#endif
    error = store_verify_inspected_body(scan->collection, &record);
    if (!error) {
        ++scan->body_records_read;
        scan->body_bytes_read += record.size;
    }
#ifdef ESP_PLATFORM
    scan->verify_elapsed_us += (uint64_t)(esp_timer_get_time() - verify_started);
#endif
    return error ? error : collect_candidate(&record, scan);
}

#ifdef ESP_PLATFORM
static void retrieval_profile(const scan_t *scan, int64_t started, int result)
{
    store_io_stats_t record_io;
    store_io_stats_read(&record_io);
    ESP_LOGI("brain_context",
             "RETRIEVAL result=%d total_us=%lld index_us=%llu verify_us=%llu index_entries=%u "
             "scope_entries=%u index_hits=%u candidates=%u bodies=%u body_bytes=%u index_files=%u "
             "index_bytes=%u record_files=%u record_bytes=%u heap_internal_free=%u psram_free=%u "
             "heap_internal_largest=%u psram_largest=%u wiki_us=%llu wiki_files=%u",
             result, (long long)(esp_timer_get_time() - started),
             (unsigned long long)scan->index_elapsed_us,
             (unsigned long long)scan->verify_elapsed_us,
             scan->search_stats.entries_read, scan->search_stats.scope_matches,
             scan->search_stats.hits, scan->candidates_checked, scan->body_records_read,
             (unsigned)scan->body_bytes_read,
             scan->search_stats.file_opens, (unsigned)scan->search_stats.bytes_read,
             record_io.file_opens, (unsigned)record_io.bytes_read,
             (unsigned)heap_caps_get_free_size(MALLOC_CAP_INTERNAL | MALLOC_CAP_8BIT),
             (unsigned)heap_caps_get_free_size(MALLOC_CAP_SPIRAM | MALLOC_CAP_8BIT),
             (unsigned)heap_caps_get_largest_free_block(MALLOC_CAP_INTERNAL | MALLOC_CAP_8BIT),
             (unsigned)heap_caps_get_largest_free_block(MALLOC_CAP_SPIRAM | MALLOC_CAP_8BIT),
             (unsigned long long)scan->wiki_elapsed_us, scan->wiki_files);
}
#endif

static int scan_collection(scan_t *scan)
{
    if (scan->collection == scan->inbox && scan->query->keyword) {
        if (scan->effective_rank_mode == CONTEXT_RANK_KEYWORD) {
            scan->term_count = 1;
            strncpy(scan->terms[0], scan->query->keyword, sizeof(scan->terms[0]) - 1);
            features((const unsigned char *)scan->query->keyword,
                     strlen(scan->query->keyword), scan->trigrams);
        }
        /* Keyword mode only needs top 6; hybrid/vector use full 12 for broader recall. */
        unsigned hit_limit = (scan->effective_rank_mode == CONTEXT_RANK_KEYWORD) ? 6 : STORE_SEARCH_INDEX_HITS;
        store_search_hit_t hits[STORE_SEARCH_INDEX_HITS];
        store_search_stats_t stats = {0};
        unsigned count = 0;
        const char *terms[HYBRID_TERMS];
        for (unsigned i = 0; i < scan->term_count; ++i) {
            terms[i] = scan->terms[i];
        }
#ifdef ESP_PLATFORM
        int64_t index_started = esp_timer_get_time();
#endif
        int indexed = store_search_index_query(scan->collection, scan->query->project,
                            scan->query->topic, scan->query->from_date, scan->query->to_date,
                            terms, scan->term_count, scan->trigrams,
                            scan_guard, scan, hits, &count, &stats);
        scan->search_stats.entries_read += stats.entries_read;
        scan->search_stats.scope_matches += stats.scope_matches;
        scan->search_stats.hits += stats.hits;
        scan->search_stats.partial |= stats.partial;
        scan->search_stats.file_opens += stats.file_opens;
        scan->search_stats.bytes_read += stats.bytes_read;
#ifdef ESP_PLATFORM
        scan->index_elapsed_us += (uint64_t)(esp_timer_get_time() - index_started);
#endif
        if (!indexed && count) {
            scan->indexed_candidates = 1;
            unsigned before = scan->count;
            for (unsigned i = 0; i < count && i < hit_limit; ++i) {
                store_record_t entry = {0};
                strcpy(entry.id, hits[i].id);
                int error = context_candidate(&entry, scan);
                if (error) {
                    return error;
                }
            }
            if (scan->count > before) {
                return 0;
            }
        } else if (indexed && indexed != ENOENT && indexed != ENOTSUP &&
                   indexed != EILSEQ && indexed != EINVAL) {
            return indexed;
        }
    }
    unsigned offset = 0;
    int more = 1;
    if (scan->effective_rank_mode == CONTEXT_RANK_HYBRID_TRIGRAM) {
        return store_list_ids(scan->collection, 0, CONTEXT_SCAN_PAGES_HYBRID * STORE_SEARCH_SCAN,
                              context_candidate, scan_guard, scan, &offset, &more);
    }
    if (scan->effective_rank_mode == CONTEXT_RANK_HYBRID_VECTOR) {
        return store_list_ids(scan->collection, 0, CONTEXT_SCAN_PAGES_VECTOR * STORE_SEARCH_SCAN,
                              context_candidate, scan_guard, scan, &offset, &more);
    }
    for (unsigned page = 0; page < CONTEXT_SCAN_PAGES_HYBRID && more; ++page) {
        unsigned next;
        int error = store_find_visible_page(scan->collection, scan->query->keyword, offset,
                                            eligible, collect_candidate, scan_guard, scan, &next, &more);
        if (error) {
            return error;
        }
        offset = next;
    }
    return 0;
}

static void escape_json(const char *text, char *output)
{
    while (*text) {
        if (*text == '\\' || *text == '"') {
            *output++ = '\\';
        }
        *output++ = *text++;
    }
    *output = 0;
}

static const char *rank_mode_name(context_rank_mode_t mode)
{
    switch (mode) {
        case CONTEXT_RANK_HYBRID_TRIGRAM: return "hybrid-trigram-v1";
        case CONTEXT_RANK_HYBRID_VECTOR: return "hybrid-vector-v1";
        default: return "keyword-v1";
    }
}

static int render(const scan_t *scan, char *output, size_t *size)
{
    const context_query_t *query = scan->query;
    const char *mode = query->history ? "history" : "current";
    size_t limit = query->budget;
    int written;
    if (query->json) {
        written = snprintf(output, limit + 1,
                          "{\"schema_version\":1,\"project\":\"%s\",\"mode\":\"%s\","
                          "\"coverage\":\"%s\",\"ranking\":\"%s\",\"sources\":[",
                          query->project, mode,
                          query->source_id ? "exact-source-lineage" :
                              scan->indexed_candidates ? "incremental-index-partial" : "bounded",
                          rank_mode_name(scan->effective_rank_mode));
    } else {
        written = snprintf(output, limit + 1, "# Context for %s\n\nMode: %s. %s.\n",
                           query->project, mode,
                           query->source_id ? "Exact source and linked wiki" : "Bounded source scan");
    }
    const char *footer_true = query->json ? "],\"budget_truncated\":true}\n" : "\nBudget truncated.\n";
    const char *footer_false = query->json ? "],\"budget_truncated\":false}\n" : "\nEnd of context.\n";
    size_t reserve = strlen(footer_false);
    if (written < 0 || (size_t)written + reserve > limit) {
        return ENOSPC;
    }
    size_t used = (size_t)written;
    unsigned included = 0;
    for (; included < scan->count; ++included) {
        const candidate_t *entry = &scan->candidates[included];
        char line[600];
        const char *kind = entry->wiki ? "wiki" : "inbox";
        if (query->json) {
            char escaped[2 * EXCERPT_LIMIT + 1], date[13] = "null";
            escape_json(entry->excerpt, escaped);
            if (entry->date[0]) {
                snprintf(date, sizeof(date), "\"%s\"", entry->date);
            }
            written = snprintf(line, sizeof(line),
                "%s{\"kind\":\"%s\",\"id\":\"%s\",\"sha256\":\"%s\",\"evidence_date\":%s,\"excerpt\":\"%s\"}",
                included ? "," : "", kind, entry->id, entry->hash, date, escaped);
        } else {
            written = snprintf(line, sizeof(line), "\nSource %s `%s`, SHA-256 `%s`, evidence %s\n\n    %s\n",
                               kind, entry->id, entry->hash,
                               entry->date[0] ? entry->date : "unknown", entry->excerpt);
        }
        if (written < 0 || (size_t)written >= sizeof(line)) {
            return EOVERFLOW;
        }
        if (used + (size_t)written + reserve > limit) {
            break;
        }
        memcpy(output + used, line, (size_t)written);
        used += (size_t)written;
    }
    const char *footer = included == scan->count ? footer_false : footer_true;
    size_t footer_size = strlen(footer);
    memcpy(output + used, footer, footer_size + 1);
    *size = used + footer_size;
    return 0;
}

static int scan_wiki(scan_t *scan, record_store_t *wiki)
{
    scan->collection = wiki;
    scan->wiki = 1;
#ifdef ESP_PLATFORM
    int64_t started = esp_timer_get_time();
    store_io_stats_t before, after;
    store_io_stats_read(&before);
#endif
    int error;
    if (scan->query->source_id) {
        unsigned offset;
        int more;
        error = store_list_ids(wiki, 0, CONTEXT_SCAN_PAGES_HYBRID * STORE_SEARCH_SCAN,
                               context_candidate, scan_guard, scan, &offset, &more);
    } else {
        error = scan_collection(scan);
    }
#ifdef ESP_PLATFORM
    store_io_stats_read(&after);
    scan->wiki_files = after.file_opens - before.file_opens;
    scan->wiki_elapsed_us = (uint64_t)(esp_timer_get_time() - started);
#endif
    return error;
}

int context_compile(record_store_t *inbox, record_store_t *wiki, const context_query_t *query,
                    store_guard_t guard, void *context, char *output, size_t capacity,
                    size_t *size)
{
#ifdef ESP_PLATFORM
    int64_t profile_started = esp_timer_get_time();
#endif
    if (!query || !contribution_valid_identifier(query->project) ||
        (query->topic && !contribution_valid_identifier(query->topic)) ||
        (query->source_id && (!store_valid_id(query->source_id) ||
                              query->keyword || query->rank_mode != CONTEXT_RANK_KEYWORD)) ||
        (query->rank_mode == CONTEXT_RANK_HYBRID_TRIGRAM && !context_valid_hybrid_query(query->keyword)) ||
        (query->rank_mode == CONTEXT_RANK_HYBRID_VECTOR && !context_valid_vector_query(query->keyword)) ||
        (query->rank_mode == CONTEXT_RANK_KEYWORD && query->keyword && !store_valid_keyword(query->keyword)) ||
        !contribution_valid_date(query->from_date) || !contribution_valid_date(query->to_date) ||
        (query->from_date && query->to_date && strcmp(query->from_date, query->to_date) > 0) ||
        query->budget < CONTEXT_MIN_BUDGET || query->budget > CONTEXT_MAX_BUDGET ||
        !output || capacity <= query->budget || !size) {
        return EINVAL;
    }
    store_io_stats_reset();

    scan_t scan = {
        .query = query,
        .collection = inbox,
        .inbox = inbox,
        .guard = guard,
        .context = context,
        .vector_index = NULL,
        .has_query_vector = 0,
        .effective_rank_mode = query->rank_mode
    };

    if (query->source_id) {
        store_record_t entry = {0};
        strcpy(entry.id, query->source_id);
        int error = scan_guard(&scan);
        if (!error) {
            error = context_candidate(&entry, &scan);
        }
        if (!error) {
            error = scan_wiki(&scan, wiki);
        }
        int result = error ? error : scan.count ? render(&scan, output, size) : ENOENT;
#ifdef ESP_PLATFORM
        retrieval_profile(&scan, profile_started, result);
#endif
        return result;
    }

    context_rank_mode_t effective_rank_mode = query->rank_mode;

    if (effective_rank_mode == CONTEXT_RANK_HYBRID_TRIGRAM) {
        parse_hybrid_terms(&scan);
    } else if (effective_rank_mode == CONTEXT_RANK_HYBRID_VECTOR) {
        parse_hybrid_terms(&scan);
        embedding_model_init(&scan.embed_model);
        if (!embedding_model_compatible(&scan.embed_model)) {
            if (query->vector_fallback) {
                effective_rank_mode = CONTEXT_RANK_HYBRID_TRIGRAM;
            } else {
                return EILSEQ;
            }
        } else {
            int error = embedding_compute(&scan.embed_model, query->keyword, strlen(query->keyword), &scan.query_vector);
            if (error) {
                if (query->vector_fallback) {
                    effective_rank_mode = CONTEXT_RANK_HYBRID_TRIGRAM;
                } else {
                    return error;
                }
            } else {
                scan.has_query_vector = 1;
            }
        }
    }

    scan.effective_rank_mode = effective_rank_mode;

    int error = scan_collection(&scan);
    if (error) {
        return error;
    }
    error = scan_wiki(&scan, wiki);
    int result = error ? error : render(&scan, output, size);
#ifdef ESP_PLATFORM
    retrieval_profile(&scan, profile_started, result);
#endif
    return result;
}

void context_features(const unsigned char *text, size_t size, uint8_t bins[TRIGRAM_BINS])
{
    features(text, size, bins);
}

static int checkpoint_id(const char *project, const char *topic, const char *parent, char *id)
{
    char key[2 * CONTRIBUTION_ID_LIMIT + STORE_ID_LENGTH + 16];
    int length = snprintf(key, sizeof(key), "checkpoint:%s:%s:%s", project, topic, parent);
    char hash[STORE_HASH_LENGTH + 1];
    int error = store_sha256(key, (size_t)length, hash);
    if (!error) {
        memcpy(id, hash, STORE_ID_LENGTH);
        id[STORE_ID_LENGTH] = 0;
    }
    return error;
}

static int checkpoint_head(record_store_t *checkpoints, const char *project, const char *topic,
                           store_guard_t guard, void *context, store_record_t *head,
                           unsigned *count)
{
    if (!contribution_valid_identifier(project) || !contribution_valid_identifier(topic)) {
        return EINVAL;
    }
    head->id[0] = 0;
    *count = 0;
    while (*count < CONTEXT_CHECKPOINT_LIMIT) {
        int error = guard ? guard(context) : 0;
        char child[STORE_ID_LENGTH + 1];
        if (!error) {
            error = checkpoint_id(project, topic, head->id, child);
        }
        store_record_t item;
        if (!error) {
            error = store_inspect_header(checkpoints, child, &item);
            if (error == ENOENT) {
                return head->id[0] ? 0 : ENOENT;
            }
        }
        if (error) {
            return error;
        }
        char stored_project[CONTRIBUTION_ID_LIMIT + 1], stored_topic[CONTRIBUTION_ID_LIMIT + 1];
        if (vault_record_scope(checkpoints->provenance, item.provenance_size, stored_project, stored_topic) ||
            strcmp(stored_project, project) != 0 || strcmp(stored_topic, topic) != 0) {
            return EILSEQ;
        }
        *head = item;
        ++*count;
    }
    return 0;
}

int context_checkpoint_latest(record_store_t *checkpoints, const char *project, const char *topic,
                              store_guard_t guard, void *context, store_record_t *head)
{
    unsigned count;
    return checkpoint_head(checkpoints, project, topic, guard, context, head, &count);
}

int context_checkpoint_save(record_store_t *checkpoints, const context_query_t *query,
                            const char *data, size_t size, store_space_t space,
                            store_guard_t guard, void *context, store_record_t *record,
                            int *replayed)
{
    if (!query || !data || !size || size > CONTEXT_MAX_BUDGET) {
        return EINVAL;
    }
    store_record_t head;
    unsigned count;
    int error = checkpoint_head(checkpoints, query->project, query->topic, guard, context, &head, &count);
    if (error && error != ENOENT) {
        return error;
    }
    if (!error) {
        char digest[STORE_HASH_LENGTH + 1];
        error = store_sha256(data, size, digest);
        if (error) {
            return error;
        }
        if (strcmp(digest, head.sha256) == 0) {
            error = store_inspect(checkpoints, head.id, record);
            if (!error) {
                *replayed = 1;
            }
            return error;
        }
    }

    if (count == CONTEXT_CHECKPOINT_LIMIT) {
        return ENOSPC;
    }
    char id[STORE_ID_LENGTH + 1];
    error = checkpoint_id(query->project, query->topic, head.id, id);
    if (error) {
        return error;
    }
    char provenance[STORE_PROVENANCE_LIMIT];
    int length = snprintf(provenance, sizeof(provenance),
        "{\"schema_version\":1,\"record_type\":\"context_checkpoint\",\"project_id\":\"%s\","
        "\"topic\":\"%s\",\"parent_id\":\"%s\",\"format\":\"%s\",\"created_at\":null}\n",
        query->project, query->topic, head.id, query->json ? "json" : "markdown");
    if (length < 0 || (size_t)length >= sizeof(provenance)) {
        return EOVERFLOW;
    }
    const store_payload_t payload = {
        .note = data, .size = size, .provenance = provenance, .provenance_size = (size_t)length,
    };
    return store_save_bundle(checkpoints, id, &payload, space, guard, context, record, replayed);
}
