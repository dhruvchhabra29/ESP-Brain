#pragma once

#include "brain_guard.h"
#include "esp_err.h"
#include <stdbool.h>

esp_err_t guard_nvs_load(guard_db_t *db);
esp_err_t guard_nvs_save(const guard_db_t *db);
esp_err_t guard_nvs_load_vault_policy(bool *require_sealed);
esp_err_t guard_nvs_save_vault_policy(bool require_sealed);
