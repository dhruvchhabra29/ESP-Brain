#pragma once

#include <stddef.h>
#include <stdint.h>

#define VECTOR_DIM 64
#define VECTOR_QUANT_BITS 4
#define VECTOR_QUANT_LEVELS (1 << VECTOR_QUANT_BITS)
#define VECTOR_SPACE_VERSION 1
#define VECTOR_SPACE_ID "esp-brain/v1/64d-4bit"
#define VECTOR_INDEX_LIMIT 128
#define VECTOR_INDEX_SCAN_LIMIT 512
#define VECTOR_SIMILARITY_THRESHOLD 128

typedef struct {
    uint8_t data[VECTOR_DIM];
} vector_t;

typedef struct {
    char id[32 + 1];
    char hash[64 + 1];
    vector_t embedding;
} vector_index_entry_t;

typedef struct {
    vector_index_entry_t entries[VECTOR_INDEX_LIMIT];
    unsigned count;
    int partial;
    int valid;
    uint16_t space_version;
    char space_id[64];
} vector_index_t;

int vector_quantize(const float *input, vector_t *output);
int vector_dequantize(const vector_t *input, float *output, size_t dim);
int vector_cosine_similarity(const vector_t *a, const vector_t *b, int16_t *similarity);
int vector_dot_product(const vector_t *a, const vector_t *b, int32_t *dot);
int vector_space_compatible(uint16_t version, const char *space_id);
int vector_index_rebuild(vector_index_t *index, void *store, void *guard, void *context);
int vector_index_add(vector_index_t *index, const char *id, const char *hash, const vector_t *embedding);
int vector_index_search(const vector_index_t *index, const vector_t *query, int limit, char results[][33], int16_t scores[], unsigned *count);
int vector_index_persist(const vector_index_t *index, void *store, void *guard, void *context);
int vector_index_load(vector_index_t *index, void *store, void *guard, void *context);
