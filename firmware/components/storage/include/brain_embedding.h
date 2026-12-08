#pragma once

#include <stddef.h>
#include <stdint.h>

#include "brain_vector.h"

#define EMBEDDING_MODEL_VERSION 1
#define EMBEDDING_MODEL_ID "esp-brain/char-trigram-64d"
#define EMBEDDING_MAX_INPUT 2048
#define EMBEDDING_TRIGRAM_BINS 128
#define EMBEDDING_TRIGRAM_SAMPLE 256

typedef struct {
    uint16_t version;
    char model_id[64];
    uint32_t seed;
} embedding_model_t;

int embedding_model_init(embedding_model_t *model);
int embedding_model_compatible(const embedding_model_t *model);
int embedding_compute(const embedding_model_t *model, const char *text, size_t len, vector_t *output);
int embedding_compute_trigrams(const embedding_model_t *model, const uint8_t trigrams[EMBEDDING_TRIGRAM_BINS], vector_t *output);
int embedding_similarity(const vector_t *a, const vector_t *b, int16_t *similarity);
