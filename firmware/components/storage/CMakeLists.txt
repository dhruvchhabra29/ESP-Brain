idf_component_register(SRCS "record_store.c" "contribution.c" "vault.c" "brain_guard.c" "brain_context.c"
                            "brain_keeper.c" "brain_health.c" "brain_cache.c" "guard_nvs.c" "usb_storage.c"
                            "brain_vector.c" "brain_embedding.c" "vault_encryption.c"
                       INCLUDE_DIRS "include"
                       PRIV_REQUIRES usb fatfs mbedtls esp_hw_support esp_timer log esp_driver_uart nvs_flash)
