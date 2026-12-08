#pragma once

#include <stdbool.h>

#include "esp_err.h"

// The caller owns the hotspot radio lease while using these functions.
esp_err_t link_station_acquire(const char *ssid, const char *password, bool scan);
void link_station_release(void);
// Called after stopping the Wi-Fi driver.
void link_station_deinit(void);
