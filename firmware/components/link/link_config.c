#include "link_config.h"

#include <stdbool.h>

#include "esp_efuse.h"
#include "mbedtls/platform_util.h"
#include "nvs.h"
#include "nvs_flash.h"
#include "nvs_sec_provider.h"

#define LINK_PARTITION "link_cfg"
#define LINK_NAMESPACE "hotspot"
#define LINK_CONFIG_KEY "profile_v1"

static esp_err_t open_profile(nvs_open_mode_t mode, nvs_handle_t *handle)
{
    static bool ready;
    static nvs_sec_scheme_t *scheme;
    if (!ready) {
        // Key provisioning is a separate, explicit hardware operation.
        if (esp_efuse_get_key_purpose(EFUSE_BLK_KEY5) != ESP_EFUSE_KEY_PURPOSE_HMAC_UP ||
            !esp_efuse_get_key_dis_read(EFUSE_BLK_KEY5) ||
            !esp_efuse_get_key_dis_write(EFUSE_BLK_KEY5)) {
            return ESP_ERR_NOT_SUPPORTED;
        }
        const nvs_sec_config_hmac_t hmac = {.hmac_key_id = HMAC_KEY5};
        nvs_sec_cfg_t keys;
        esp_err_t result = scheme ? ESP_OK : nvs_sec_provider_register_hmac(&hmac, &scheme);
        if (result == ESP_OK) {
            result = nvs_flash_read_security_cfg_v2(scheme, &keys);
            if (result == ESP_OK) {
                result = nvs_flash_secure_init_partition(LINK_PARTITION, &keys);
            }
            mbedtls_platform_zeroize(&keys, sizeof(keys));
        }
        if (result != ESP_OK) {
            return result;
        }
        ready = true;
    }
    return nvs_open_from_partition(LINK_PARTITION, LINK_NAMESPACE, mode, handle);
}

esp_err_t link_config_read(char *frame, size_t *size)
{
    nvs_handle_t handle;
    esp_err_t result = open_profile(NVS_READONLY, &handle);
    if (result == ESP_OK) {
        result = nvs_get_blob(handle, LINK_CONFIG_KEY, frame, size);
        nvs_close(handle);
    }
    return result;
}

esp_err_t link_config_save(const char *frame, size_t size)
{
    nvs_handle_t handle;
    esp_err_t result = open_profile(NVS_READWRITE, &handle);
    if (result == ESP_OK) {
        result = nvs_set_blob(handle, LINK_CONFIG_KEY, frame, size);
        if (result == ESP_OK) {
            result = nvs_commit(handle);
        }
        nvs_close(handle);
    }
    return result;
}

esp_err_t link_config_forget(void)
{
    nvs_handle_t handle;
    esp_err_t result = open_profile(NVS_READWRITE, &handle);
    if (result == ESP_OK) {
        result = nvs_erase_key(handle, LINK_CONFIG_KEY);
        if (result == ESP_OK) {
            result = nvs_commit(handle);
        }
        nvs_close(handle);
    }
    return result == ESP_ERR_NVS_NOT_FOUND ? ESP_OK : result;
}
