#pragma once

#include "brain_guard.h"
#include "esp_err.h"

esp_err_t guard_nvs_load(guard_db_t *db);
esp_err_t guard_nvs_save(const guard_db_t *db);
