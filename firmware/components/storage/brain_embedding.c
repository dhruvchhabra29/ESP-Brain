#include "brain_embedding.h"

#include <errno.h>
#include <math.h>
#include <stdint.h>
#include <string.h>

#include "brain_vector.h"

static uint32_t xorshift32(uint32_t *state)
{
    uint32_t x = *state;
    x ^= x << 13;
    x ^= x >> 17;
    x ^= x << 5;
    *state = x;
    return x;
}

static uint32_t trigram_hash(unsigned char a, unsigned char b, unsigned char c)
{
    return ((uint32_t)a * 1000003u) ^ ((uint32_t)b * 1000033u) ^ ((uint32_t)c * 1000037u);
}

static unsigned char lower_ascii(unsigned char c)
{
    return (c >= 'A' && c <= 'Z') ? c + ('a' - 'A') : c;
}

static int term_char(unsigned char c)
{
    c = lower_ascii(c);
    return (c >= 'a' && c <= 'z') || (c >= '0' && c <= '9') || c == '-' || c == '_';
}

int embedding_model_init(embedding_model_t *model)
{
    if (!model) {
        return EINVAL;
    }
    model->version = EMBEDDING_MODEL_VERSION;
    strncpy(model->model_id, EMBEDDING_MODEL_ID, sizeof(model->model_id) - 1);
    model->model_id[sizeof(model->model_id) - 1] = 0;
    model->seed = 0x9E3779B9u;
    return 0;
}

int embedding_model_compatible(const embedding_model_t *model)
{
    if (!model) {
        return 0;
    }
    return model->version == EMBEDDING_MODEL_VERSION &&
           strcmp(model->model_id, EMBEDDING_MODEL_ID) == 0;
}

static void extract_trigrams(const unsigned char *text, size_t len, uint8_t bins[EMBEDDING_TRIGRAM_BINS], unsigned max_samples)
{
    unsigned first = ' ', second = ' ';
    unsigned samples = 0;

    for (size_t i = 0; i <= len && samples < max_samples; ++i) {
        unsigned current = (i < len && term_char(text[i])) ? lower_ascii(text[i]) : ' ';
        if (current == ' ' && second == ' ') {
            continue;
        }
        unsigned bucket = (first * 109 + second * 43 + current * 31) % EMBEDDING_TRIGRAM_BINS;
        if (bins[bucket] < 4) {
            ++bins[bucket];
        }
        first = second;
        second = current;
        ++samples;
    }
}

int embedding_compute(const embedding_model_t *model, const char *text, size_t len, vector_t *output)
{
    if (!model || !embedding_model_compatible(model) || !text || !output) {
        return EINVAL;
    }
    if (len > EMBEDDING_MAX_INPUT) {
        len = EMBEDDING_MAX_INPUT;
    }

    uint8_t trigrams[EMBEDDING_TRIGRAM_BINS] = {0};
    extract_trigrams((const unsigned char *)text, len, trigrams, EMBEDDING_TRIGRAM_SAMPLE);

    uint32_t state = model->seed;
    float dense[VECTOR_DIM] = {0};

    for (int i = 0; i < EMBEDDING_TRIGRAM_BINS; ++i) {
        if (trigrams[i] == 0) {
            continue;
        }
        uint32_t h = trigram_hash((unsigned char)i, 0, 0);
        state ^= h;
        for (int d = 0; d < VECTOR_DIM; ++d) {
            uint32_t r = xorshift32(&state);
            float v = ((int32_t)(r & 0xFFFF) - 32768) / 32768.0f;
            dense[d] += v * trigrams[i];
        }
    }

    float norm = 0.0f;
    for (int d = 0; d < VECTOR_DIM; ++d) {
        norm += dense[d] * dense[d];
    }
    norm = sqrtf(norm);
    if (norm > 0.0f) {
        for (int d = 0; d < VECTOR_DIM; ++d) {
            dense[d] /= norm;
        }
    }

    return vector_quantize(dense, output);
}

int embedding_compute_trigrams(const embedding_model_t *model, const uint8_t trigrams[EMBEDDING_TRIGRAM_BINS], vector_t *output)
{
    if (!model || !embedding_model_compatible(model) || !trigrams || !output) {
        return EINVAL;
    }

    uint32_t state = model->seed;
    float dense[VECTOR_DIM] = {0};

    for (int i = 0; i < EMBEDDING_TRIGRAM_BINS; ++i) {
        if (trigrams[i] == 0) {
            continue;
        }
        uint32_t h = trigram_hash((unsigned char)i, 0, 0);
        state ^= h;
        for (int d = 0; d < VECTOR_DIM; ++d) {
            uint32_t r = xorshift32(&state);
            float v = ((int32_t)(r & 0xFFFF) - 32768) / 32768.0f;
            dense[d] += v * trigrams[i];
        }
    }

    float norm = 0.0f;
    for (int d = 0; d < VECTOR_DIM; ++d) {
        norm += dense[d] * dense[d];
    }
    norm = sqrtf(norm);
    if (norm > 0.0f) {
        for (int d = 0; d < VECTOR_DIM; ++d) {
            dense[d] /= norm;
        }
    }

    return vector_quantize(dense, output);
}

int embedding_similarity(const vector_t *a, const vector_t *b, int16_t *similarity)
{
    return vector_cosine_similarity(a, b, similarity);
}
