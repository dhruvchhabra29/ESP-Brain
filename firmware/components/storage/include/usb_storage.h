#pragma once

#include "esp_err.h"
#include "record_store.h"

typedef enum {
    STORAGE_STATUS,
    STORAGE_SAVE_DEMO,
    STORAGE_READ,
    STORAGE_EXPORT,
    STORAGE_EJECT,
} storage_command_t;

esp_err_t usb_storage_start(void);
esp_err_t usb_storage_submit(storage_command_t command, const char *id, unsigned offset);
