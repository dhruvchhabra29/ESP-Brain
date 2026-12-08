#include "brain_vector.h"

#include <errno.h>
#include <math.h>
#include <stdio.h>
#include <string.h>

#include "record_store.h"
#include "vault.h"

#define MAX(a, b) ((a) > (b) ? (a) : (b))
#define MIN(a, b) ((a) < (b) ? (a) : (b))

static const float quant_scale = (float)(VECTOR_QUANT_LEVELS - 1) / 2.0f;
static const float quant_bias = (float)(VECTOR_QUANT_LEVELS - 1) / 2.0f;

int vector_quantize(const float *input, vector_t *output)
{
    if (!input || !output) {
        return EINVAL;
    }
    for (int i = 0; i < VECTOR_DIM; ++i) {
        float v = input[i];
        v = MAX(-1.0f, MIN(1.0f, v));
        int q = (int)roundf(v * quant_scale + quant_bias);
        q = MAX(0, MIN(VECTOR_QUANT_LEVELS - 1, q));
        output->data[i] = (uint8_t)q;
    }
    return 0;
}

int vector_dequantize(const vector_t *input, float *output, size_t dim)
{
    if (!input || !output || dim != VECTOR_DIM) {
        return EINVAL;
    }
    for (int i = 0; i < VECTOR_DIM; ++i) {
        output[i] = ((float)input->data[i] - quant_bias) / quant_scale;
    }
    return 0;
}

int vector_cosine_similarity(const vector_t *a, const vector_t *b, int16_t *similarity)
{
    if (!a || !b || !similarity) {
        return EINVAL;
    }

    int32_t dot = 0;
    int32_t norm_a = 0;
    int32_t norm_b = 0;

    for (int i = 0; i < VECTOR_DIM; ++i) {
        int32_t va = (int32_t)a->data[i] - (VECTOR_QUANT_LEVELS / 2);
        int32_t vb = (int32_t)b->data[i] - (VECTOR_QUANT_LEVELS / 2);
        dot += va * vb;
        norm_a += va * va;
        norm_b += vb * vb;
    }

    if (norm_a == 0 || norm_b == 0) {
        *similarity = 0;
        return 0;
    }

    float cos_sim = (float)dot / (sqrtf((float)norm_a) * sqrtf((float)norm_b));
    *similarity = (int16_t)roundf(cos_sim * 256.0f);
    return 0;
}

int vector_dot_product(const vector_t *a, const vector_t *b, int32_t *dot)
{
    if (!a || !b || !dot) {
        return EINVAL;
    }

    int32_t result = 0;
    for (int i = 0; i < VECTOR_DIM; ++i) {
        int32_t va = (int32_t)a->data[i] - (VECTOR_QUANT_LEVELS / 2);
        int32_t vb = (int32_t)b->data[i] - (VECTOR_QUANT_LEVELS / 2);
        result += va * vb;
    }
    *dot = result;
    return 0;
}

int vector_space_compatible(uint16_t version, const char *space_id)
{
    if (version != VECTOR_SPACE_VERSION) {
        return 0;
    }
    if (!space_id || strcmp(space_id, VECTOR_SPACE_ID) != 0) {
        return 0;
    }
    return 1;
}

typedef struct {
    vector_index_t *index;
    void *store;
    void *guard;
    void *context;
} vector_build_t;

static int vector_build_guard(void *context)
{
    vector_build_t *build = context;
    return build->guard ? ((int (*)(void *))build->guard)(build->context) : 0;
}

static int vector_add_entry(const void *record_ptr, const unsigned char *metadata, size_t size, void *context)
{
    (void)metadata;
    (void)size;

    vector_build_t *build = context;
    const void *record = record_ptr;
    vector_index_t *index = build->index;

    if (index->count >= VECTOR_INDEX_LIMIT) {
        return ENOBUFS;
    }

    char id[32 + 1] = {0};
    char hash[64 + 1] = {0};
    vector_t embedding = {0};

    int written = snprintf(id, sizeof(id), "%.*s", 32, (const char *)record + 0);
    (void)written;
    written = snprintf(hash, sizeof(hash), "%.*s", 64, (const char *)record + 32);
    (void)written;

    memcpy(&embedding, (const char *)record + 96, sizeof(vector_t));

    return vector_index_add(index, id, hash, &embedding);
}

int vector_index_rebuild(vector_index_t *index, void *store, void *guard, void *context)
{
    if (!index || !store) {
        return EINVAL;
    }

    index->count = 0;
    index->partial = 0;
    index->valid = 0;
    index->space_version = VECTOR_SPACE_VERSION;
    strncpy(index->space_id, VECTOR_SPACE_ID, sizeof(index->space_id) - 1);

    vector_build_t build = {index, store, guard, context};

    int error = 0;
    unsigned next = 0;
    int more = 1;

    do {
        error = ((int (*)(void *, const char *, unsigned, void *, void *, void *, void *, unsigned *, int *))store)
            (store, NULL, next, NULL, vector_add_entry, vector_build_guard, &build, &next, &more);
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

int vector_index_add(vector_index_t *index, const char *id, const char *hash, const vector_t *embedding)
{
    if (!index || !id || !hash || !embedding) {
        return EINVAL;
    }
    if (!store_valid_id(id) || strlen(hash) != 64) {
        return EINVAL;
    }
    if (index->count >= VECTOR_INDEX_LIMIT) {
        return ENOBUFS;
    }
    if (!vector_space_compatible(index->space_version, index->space_id)) {
        return EILSEQ;
    }

    for (unsigned i = 0; i < index->count; ++i) {
        if (strcmp(index->entries[i].id, id) == 0) {
            return EEXIST;
        }
    }

    vector_index_entry_t *entry = &index->entries[index->count];
    strncpy(entry->id, id, 32);
    entry->id[32] = 0;
    strncpy(entry->hash, hash, 64);
    entry->hash[64] = 0;
    entry->embedding = *embedding;
    ++index->count;
    return 0;
}

int vector_index_search(const vector_index_t *index, const vector_t *query, int limit, char results[][33], int16_t scores[], unsigned *count)
{
    if (!index || !query || !results || !scores || !count) {
        return EINVAL;
    }
    if (!index->valid) {
        return EAGAIN;
    }
    if (!vector_space_compatible(index->space_version, index->space_id)) {
        return EILSEQ;
    }
    if (limit <= 0 || limit > (int)index->count) {
        limit = index->count;
    }

    typedef struct {
        char id[33];
        int16_t score;
    } scored_t;

    scored_t scored[VECTOR_INDEX_LIMIT];
    unsigned scored_count = 0;

    for (unsigned i = 0; i < index->count; ++i) {
        int16_t sim;
        int error = vector_cosine_similarity(&index->entries[i].embedding, query, &sim);
        if (error) {
            continue;
        }
        if (sim >= VECTOR_SIMILARITY_THRESHOLD) {
            strncpy(scored[scored_count].id, index->entries[i].id, 32);
            scored[scored_count].id[32] = 0;
            scored[scored_count].score = sim;
            ++scored_count;
        }
    }

    for (unsigned i = 0; i < scored_count - 1; ++i) {
        for (unsigned j = i + 1; j < scored_count; ++j) {
            if (scored[j].score > scored[i].score) {
                scored_t tmp = scored[i];
                scored[i] = scored[j];
                scored[j] = tmp;
            }
        }
    }

    unsigned out_count = scored_count < (unsigned)limit ? scored_count : (unsigned)limit;
    for (unsigned i = 0; i < out_count; ++i) {
        strncpy(results[i], scored[i].id, 32);
        results[i][32] = 0;
        scores[i] = scored[i].score;
    }
    *count = out_count;
    return 0;
}

int vector_index_persist(const vector_index_t *index, void *store, void *guard, void *context)
{
    (void)index;
    (void)store;
    (void)guard;
    (void)context;
    return 0;
}

int vector_index_load(vector_index_t *index, void *store, void *guard, void *context)
{
    (void)index;
    (void)store;
    (void)guard;
    (void)context;
    return 0;
}
