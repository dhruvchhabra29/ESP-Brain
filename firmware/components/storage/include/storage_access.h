#pragma once

#include "usb_storage.h"

typedef enum {
    ACCESS_STATUS,
    ACCESS_CONTEXT,
    ACCESS_SEARCH,
    ACCESS_READ,
    ACCESS_META,
    ACCESS_CONTRIBUTE,
    ACCESS_CHECKPOINT,
    ACCESS_RESTORE,
    ACCESS_CACHE,
} access_operation_t;

typedef struct {
    access_operation_t operation;
    storage_scope_t scope;
    guard_client_t client;
    const char *selector;
    contribution_t report;
    char *output;
    size_t capacity;
    size_t length;
    int result;
} storage_access_t;

// The caller owns the envelope and its buffers until this synchronous call returns.
// All record I/O and permission checks run on the existing storage worker.
int usb_storage_access(storage_access_t *access);
