#pragma once

#include <stddef.h>

typedef struct {
    const char *id;
    const char *source_hash;
    const char *binding;
    char *evidence;
    size_t capacity;
    const char *draft;
    size_t draft_size;
    unsigned generation;
    int result;
} storage_provider_t;

// Physical owner only. Runs on the same worker as other storage operations.
// Read initializes the generation. A subsequent draft write requires that volume.
int usb_storage_provider(storage_provider_t *job);
