#pragma once

#include <stddef.h>

#include "esp_err.h"

esp_err_t link_config_read(char *frame, size_t *size);
esp_err_t link_config_save(const char *frame, size_t size);
esp_err_t link_config_forget(void);
