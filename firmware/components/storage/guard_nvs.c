#include "guard_nvs.h"

#include "nvs.h"
#include "nvs_flash.h"

#define GUARD_NAMESPACE "brain_guard"
#define GUARD_KEY "clients_v1"
#define VAULT_POLICY_KEY "vault_sealed"

esp_err_t guard_nvs_load(guard_db_t *db)
{
    esp_err_t error = nvs_flash_init();
    if (error != ESP_OK) {
        return error;
    }
    nvs_handle_t handle;
    error = nvs_open(GUARD_NAMESPACE, NVS_READONLY, &handle);
    if (error == ESP_OK) {
        size_t size = sizeof(*db);
        error = nvs_get_blob(handle, GUARD_KEY, db, &size);
        if (error == ESP_OK && (size != sizeof(*db) || guard_validate_db(db))) {
            error = ESP_ERR_INVALID_STATE;
        }
        nvs_close(handle);
    }
    if (error == ESP_ERR_NVS_NOT_FOUND) {
        *db = (guard_db_t){.version = GUARD_DB_VERSION};
        return ESP_OK;
    }
    return error;
}

esp_err_t guard_nvs_save(const guard_db_t *db)
{
    nvs_handle_t handle;
    esp_err_t error = nvs_open(GUARD_NAMESPACE, NVS_READWRITE, &handle);
    if (error == ESP_OK) {
        error = nvs_set_blob(handle, GUARD_KEY, db, sizeof(*db));
        if (error == ESP_OK) {
            error = nvs_commit(handle);
        }
        nvs_close(handle);
    }
    return error;
}

esp_err_t guard_nvs_load_vault_policy(bool *require_sealed)
{
    nvs_handle_t handle;
    uint8_t value = 0;
    esp_err_t error = nvs_open(GUARD_NAMESPACE, NVS_READONLY, &handle);
    if (error == ESP_OK) {
        error = nvs_get_u8(handle, VAULT_POLICY_KEY, &value);
        nvs_close(handle);
    }
    if (error == ESP_ERR_NVS_NOT_FOUND) {
        error = ESP_OK;
    }
    if (error != ESP_OK || value > 1) {
        *require_sealed = true;
        return error != ESP_OK ? error : ESP_ERR_INVALID_STATE;
    }
    *require_sealed = value != 0;
    return ESP_OK;
}

esp_err_t guard_nvs_save_vault_policy(bool require_sealed)
{
    nvs_handle_t handle;
    esp_err_t error = nvs_open(GUARD_NAMESPACE, NVS_READWRITE, &handle);
    if (error == ESP_OK) {
        error = nvs_set_u8(handle, VAULT_POLICY_KEY, require_sealed ? 1 : 0);
        if (error == ESP_OK) {
            error = nvs_commit(handle);
        }
        nvs_close(handle);
    }
    return error;
}
