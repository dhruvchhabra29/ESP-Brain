#pragma once

#include <stddef.h>

#include "esp_err.h"

#define LINK_FRAME_LIMIT 4096

esp_err_t brain_link_start(char *frame, size_t size);
esp_err_t brain_link_stop(void);
int brain_link_running(void);
void brain_link_peer_status(void);
esp_err_t brain_link_check(char *frame, size_t size);
